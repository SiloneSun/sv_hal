#include "app/hid/hid_service.h"
#include "hid_test_endpoint.h"
#include <chrono>
#include <cstdlib>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
namespace {
using namespace sx_app::snh;
void check(bool value) { if (!value) { std::abort(); } return; }
void wait_for(const std::function<bool()>& condition)
{
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (!condition() && std::chrono::steady_clock::now() < end) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    check(condition()); return;
}
class channel final : public hid_channel {
public:
    bool open(const std::string&) override { ++opens; return opens > failed_opens; }
    read_result receive(wire_report& out, const std::atomic<bool>& stopping) override {
        if (stopping) { return read_result::cancelled; }
        { std::lock_guard<std::mutex> lock(mutex); if (!incoming.empty()) { out = incoming.front(); incoming.pop_front(); return read_result::report; } }
        std::this_thread::sleep_for(std::chrono::milliseconds(1)); return read_result::idle;
    }
    bool send(const std::vector<wire_report>& reports, const std::atomic<bool>& stopping) override {
        sending = true;
        while (block_send && !stopping) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
        if (stopping) { sending = false; return false; }
        std::lock_guard<std::mutex> lock(mutex);
        for (const auto& report : reports) { outgoing.push_back(report); }
        sending = false; return true;
    }
    void close() override { ++closes; return; }
    void push(const message& request) {
        const auto reports = encode(request); std::lock_guard<std::mutex> lock(mutex);
        for (const auto& report : reports) { incoming.push_back(report); } return;
    }
    message response() {
        assembler assembler; std::optional<message> response;
        wait_for([&] {
            std::lock_guard<std::mutex> lock(mutex);
            while (!outgoing.empty()) {
                packet part; check(decode(outgoing.front(), part)); outgoing.pop_front();
                response = assembler.accept(part, 0); if (response) { return true; }
            }
            return false;
        });
        return *response;
    }
    unsigned failed_opens{0};
    std::atomic<unsigned> opens{0}, closes{0};
    std::atomic<bool> sending{false}, block_send{false};
private:
    std::mutex mutex;
    std::deque<wire_report> incoming, outgoing;
};
}
int main()
{
    {
        hid_test_endpoint app; auto io = std::make_unique<channel>(); auto* channel = io.get(); channel->failed_opens = 1;
        sx_app::hid_service service(app, std::move(io));
        check(!service.start({"relative"}) && service.start({"/dev/hidg-test"}));
        wait_for([channel] { return channel->opens >= 2; }); // 节点晚出现，无须重启相机。
        message hello{1, kHello, 1, 0, "{\"protocol\":\"SNH/1\",\"host\":\"sn_webhid/0.1\"}"};
        channel->push(hello); const auto response = channel->response(); check(response.session != 0);
        message prepare{1, kCamera, 2, response.session, "{\"operation\":\"prepare_preview\"}"};
        channel->push(prepare); const auto ack = channel->response(); check(app.camera_calls == 1);
        channel->push(prepare); check(channel->response().body == ack.body && app.camera_calls == 1);
        channel->push({1, kGimbal, 3, response.session, "{\"operation\":\"acquire\"}"}); channel->response();
        service.stop(); check(!service.running() && app.releases == 1 && channel->closes > 0);
        service.stop();
    }
    {
        hid_test_endpoint app; auto io = std::make_unique<channel>(); auto* channel = io.get();
        sx_app::hid_service service(app, std::move(io)); check(service.start());
        channel->push({1, kHello, 1, 0, "{\"protocol\":\"SNH/1\",\"host\":\"sn_webhid/0.1\"}"});
        const auto response = channel->response();
        channel->block_send = true;
        channel->push({1, kGimbal, 2, response.session, "{\"operation\":\"acquire\"}"});
        wait_for([channel] { return channel->sending.load(); });
        service.stop(); check(!service.running() && app.releases == 1); // 回包阻塞时关闭仍归还已取得的控制权。
    }
    return 0;
}

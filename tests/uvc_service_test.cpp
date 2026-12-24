#include "app/uvc/uvc_protocol_adapter.h"
#include <atomic>
#include <cstdlib>
#include <thread>
#include <vector>
namespace {
void check(bool result) { if (!result) { std::abort(); } return; }
class fake_device final : public hal::uvc_device {
public:
    hal::uvc_event_handler* handler = nullptr;
    int preparation = hal::CONTROL_INVALID_STATE;
    unsigned preparations = 0, releases = 0;
    int preparation_status() const override { return preparation; }
    int prepare(hal::uvc_event_handler& callbacks, const std::string&) override {
        ++preparations; handler = &callbacks; preparation = hal::CONTROL_WOULD_BLOCK; return 0;
    }
    void request_release() override { return; }
    int release() override { ++releases; preparation = hal::CONTROL_INVALID_STATE; return 0; }
};
class fake_app final : public sx_app::application_control {
public:
    std::vector<sx_app::camera_command> commands;
    bool full = false, delay = false;
    std::uint64_t completed = 0;
    sx_app::submission submit(const sx_app::camera_command& command) override {
        if (full) { return {sx_app::submission_status::queue_full, 0}; }
        commands.push_back(command);
        if (!delay) { completed = commands.size(); }
        return {sx_app::submission_status::accepted, commands.size()};
    }
    std::optional<sx_app::camera_result> query_camera_command_result(std::uint64_t id) const override {
        sx_app::camera_result result;
        result.id = id;
        result.state = id <= completed ? sx_app::request_state::completed : sx_app::request_state::executing;
        if (id <= completed) { result.camera_status = 0; }
        return result;
    }
    sx_app::test_submission submit(const sx_app::start_test_command&) override { return {}; }
    bool submit(const sx_app::stop_test_command&) override { return false; }
    sx_app::gimbal_command_reply submit(const sx_app::gimbal_command&) override { return {}; }
    sx_app::camera_control_snapshot query_camera_status() const override { return {}; }
    std::optional<sx_app::test_snapshot> query_test_status() const override { return {}; }
    sx_app::gimbal_snapshot query_gimbal_status() const override { return {}; }
};
}
int main()
{
    fake_app app;
    auto backend = std::make_unique<fake_device>();
    auto* usb = backend.get();
    sx_app::uvc_protocol_adapter service(app, std::move(backend));
    check(service.releaseUvc() == 0 && usb->releases == 0);
    check(service.prepareUvc() == 0 && service.preparation_status() == hal::CONTROL_WOULD_BLOCK);
    check(service.prepareUvc() == 0 && usb->preparations == 1); // 重复prepare不重复注册。
    usb->preparation = hal::CONTROL_OK;
    check(service.preparation_status() == 0);
    check(app.commands.empty()); // 服务prepared没有申请Sensor、编码器或预选视频尺寸。
    std::atomic<bool> done{false};
    int status = -1;
    std::thread callback([&] {
        status = usb->handler->start_stream({hal::video_codec::H264, 1920, 1080, 30, 1});
        done = true;
    });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (!done && std::chrono::steady_clock::now() < deadline) {
        service.tick(); service.wait_for_work(std::chrono::milliseconds(1));
    }
    check(done); callback.join();
    check(status == 0 && app.commands.size() == 2 &&
        app.commands[0].operation == sx_app::camera_operation::stop_uvc &&
        app.commands[1].operation == sx_app::camera_operation::start_uvc &&
        app.commands[1].uvc.width == 1920 && app.commands[1].uvc.height == 1080);
    // 主机关闭视频，只提交stop，不关闭框架；prepared状态保持。
    done = false;
    std::thread host_stop([&] { status = usb->handler->stop_stream(); done = true; });
    const auto stopped_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (!done && std::chrono::steady_clock::now() < stopped_deadline) {
        service.tick(); service.wait_for_work(std::chrono::milliseconds(1));
    }
    check(done); host_stop.join();
    check(status == 0 && app.commands.back().operation == sx_app::camera_operation::stop_uvc &&
        service.preparation_status() == 0 && usb->releases == 0);
    app.full = true;
    service.beginReleaseUvc(); service.tick();
    check(!service.settled()); // 满队列不丢弃释放请求。
    app.full = false;
    for (unsigned i = 0; i < 3; ++i) { service.tick(); }
    check(service.settled() && app.commands.back().operation == sx_app::camera_operation::stop_uvc);
    check(service.releaseUvc() == 0 && service.preparation_status() == hal::CONTROL_INVALID_STATE);
    check(service.releaseUvc() == 0); // 重复release不重复释放平台。
    check(service.prepareUvc() == 0 && usb->preparations == 2);
    check(service.preparation_status() == hal::CONTROL_WOULD_BLOCK);
    usb->preparation = hal::CONTROL_IO_ERROR;
    check(service.preparation_status() == hal::CONTROL_IO_ERROR); // 异步失败不能伪报prepared。
    service.beginReleaseUvc();
    for (unsigned i = 0; i < 3; ++i) { service.tick(); }
    check(service.settled() && service.releaseUvc() == 0);
    // 启动命令未完成时退出：先唤醒USB回调，再等旧命令结束并补偿释放。
    fake_app slow;
    slow.delay = true;
    auto delayed_backend = std::make_unique<fake_device>();
    auto* delayed_usb = delayed_backend.get();
    sx_app::uvc_protocol_adapter delayed(slow, std::move(delayed_backend));
    check(delayed.prepareUvc() == 0);
    delayed_usb->preparation = hal::CONTROL_OK;
    std::atomic<bool> returned{false};
    std::thread in_flight([&] {
        delayed_usb->handler->start_stream({hal::video_codec::H264, 1920, 1080, 30, 1});
        returned = true;
    });
    const auto submitted_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (slow.commands.empty() && std::chrono::steady_clock::now() < submitted_deadline) {
        delayed.tick(); delayed.wait_for_work(std::chrono::milliseconds(1));
    }
    check(!slow.commands.empty());
    delayed.beginReleaseUvc();
    in_flight.join();
    check(returned && !delayed.settled());
    slow.delay = false; slow.completed = slow.commands.size();
    for (unsigned i = 0; i < 4; ++i) { delayed.tick(); }
    check(delayed.settled() && slow.commands.back().operation == sx_app::camera_operation::stop_uvc);
    check(delayed.releaseUvc() == 0);
    return 0;
}

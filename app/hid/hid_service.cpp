#include "hid_service.h"
#include "hid_app_endpoint.h"
#include "utils/logging.h"
#include <chrono>
#include <cerrno>
#include <fcntl.h>
#include <stdexcept>
#include <utility>
#include <unistd.h>
namespace sx_app {
namespace {
constexpr auto kRetryInterval = std::chrono::milliseconds(1000);
constexpr auto kDiagnosticInterval = std::chrono::seconds(5);
std::uint32_t random_session_seed()
{
    const int descriptor = ::open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (descriptor < 0) { throw std::runtime_error("cannot open session random source"); }
    std::uint32_t seed = 0; std::size_t received = 0;
    while (received < sizeof(seed)) {
        const auto count = ::read(descriptor, reinterpret_cast<char*>(&seed) + received, sizeof(seed) - received);
        if (count < 0 && errno == EINTR) { continue; }
        if (count <= 0) { ::close(descriptor); throw std::runtime_error("cannot read session random source"); }
        received += static_cast<std::size_t>(count);
    }
    ::close(descriptor); return seed;
}
std::uint64_t monotonic_ms()
{
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
}
hid_service::hid_service(application_control& app, std::unique_ptr<snh::hid_channel> channel) : app(app), channel(std::move(channel)) {}
hid_service::~hid_service() { stop(); }
bool hid_service::start(const hid_config& value)
{
    if (worker.joinable() || !channel || value.device.rfind("/dev/", 0) != 0 || value.device.size() > 256) { return false; }
    config = value; stopping.store(false); active.store(true);
    try { worker = std::thread(&hid_service::run, this); }
    catch (...) { stopping.store(true); active.store(false); return false; }
    return true;
}
void hid_service::wait_retry()
{
    std::unique_lock<std::mutex> lock(retry_mutex);
    retry.wait_for(lock, kRetryInterval, [this] { return stopping.load(); }); return;
}
void hid_service::run()
{
    try {
        snh::app_endpoint endpoint(app, random_session_seed()); snh::assembler assembler;
        auto next_diagnostic = std::chrono::steady_clock::now();
        bool opened = false;
        SV_LOG_INFO("hid", "SNH/1 service waiting for %s; wire_report=64 report_id=0xaa", config.device.c_str());
        while (!stopping.load()) {
            if (!opened) {
                if (!channel->open(config.device)) { wait_retry(); continue; }
                opened = true;
                SV_LOG_INFO("hid", "HID node opened: %s; awaiting SNH/1 hello", config.device.c_str());
            }
            snh::wire_report report{};
            const auto read = channel->receive(report, stopping);
            if (read == snh::read_result::cancelled) { break; }
            if (read == snh::read_result::idle) { continue; }
            if (read == snh::read_result::failed) {
                endpoint.reset(); assembler.clear(); channel->close(); opened = false; wait_retry(); continue;
            }
            snh::packet part;
            if (!snh::decode(report, part) || part.kind != 1) {
                if (std::chrono::steady_clock::now() >= next_diagnostic) {
                    SV_LOG_WARN("hid", "invalid HID report discarded: id=0x%02x; check SNH/1 framing/CRC", static_cast<unsigned>(report[0]));
                    next_diagnostic = std::chrono::steady_clock::now() + kDiagnosticInterval;
                }
                continue;
            }
            const auto request = assembler.accept(part, monotonic_ms());
            if (!request) { continue; }
            const auto response = endpoint.handle(*request);
            if (!response) { continue; }
            if (!channel->send(snh::encode(*response), stopping)) {
                SV_LOG_WARN("hid", "HID reply write failed/expired: cmd=0x%04x request=%u; resetting link", static_cast<unsigned>(request->command), request->request_id);
                endpoint.reset(); assembler.clear(); channel->close(); opened = false; wait_retry(); continue;
            }
            if (request->command == snh::kHello && response->body.find("\"protocol\":\"SNH/1\"") != std::string::npos) {
                assembler.clear(); // 新握手不能沿用旧连接尚未完成的分包。
                SV_LOG_INFO("hid", "SNH/1 handshake complete: session=%u", response->session);
            }
        }
        endpoint.reset(); channel->close();
    } catch (const std::exception& error) {
        SV_LOG_ERROR("hid", "HID worker stopped: %s", error.what()); channel->close();
    } catch (...) { SV_LOG_ERROR("hid", "HID worker stopped with unknown error"); channel->close(); }
    active.store(false); return;
}
void hid_service::stop()
{
    stopping.store(true); retry.notify_all();
    if (worker.joinable()) { worker.join(); }
    active.store(false); return;
}
}

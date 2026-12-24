#include "app/uvc/uvc_protocol_adapter.h"
#include <array>
#include <cstdlib>
#include <cstring>
#include <vector>
namespace {
void check(bool value) { if (!value) { std::abort(); } return; }
class device final : public hal::uvc_device {
public:
    hal::uvc_event_handler* handler = nullptr;
    bool disconnect_on_release = false;
    int prepare(hal::uvc_event_handler& value, const std::string&) override { handler = &value; return 0; }
    int preparation_status() const override { return 0; }
    void request_release() override { return; }
    int release() override { if (disconnect_on_release && handler) { handler->control_disconnected(); } return 0; }
};
class application final : public sx_app::application_control {
public:
    std::vector<sx_app::camera_command> camera;
    std::vector<sx_app::gimbal_command> gimbal;
    hal::exposure_status exposure{true, 12300, 100, 33300};
    int camera_result = 0;
    bool accept_lease = true;
    sx_app::camera_control_snapshot snapshot;
    bool camera_pending = false;
    sx_app::submission submit(const sx_app::camera_command& command) override {
        camera.push_back(command);
        return {sx_app::submission_status::accepted, camera.size()};
    }
    std::optional<sx_app::camera_result> query_camera_command_result(std::uint64_t id) const override {
        sx_app::camera_result result;
        result.id = id; result.state = camera_pending ? sx_app::request_state::queued : sx_app::request_state::completed; result.camera_status = camera_result;
        if (camera.back().operation == sx_app::camera_operation::query_exposure) { result.exposure = exposure; }
        return result;
    }
    sx_app::gimbal_command_reply submit(const sx_app::gimbal_command& command) override {
        gimbal.push_back(command);
        if (command.operation == sx_app::app_gimbal_operation::acquire) {
            return {accept_lease ? 0 : hal::CONTROL_WOULD_BLOCK, 0, accept_lease ? 123u : 0u};
        }
        return {0, gimbal.size(), 0};
    }
    sx_app::test_submission submit(const sx_app::start_test_command&) override { return {}; }
    bool submit(const sx_app::stop_test_command&) override { return false; }
    sx_app::camera_control_snapshot query_camera_status() const override { return snapshot; }
    std::optional<sx_app::test_snapshot> query_test_status() const override { return {}; }
    sx_app::gimbal_snapshot query_gimbal_status() const override { return {}; }
};
using packet = std::array<std::uint8_t, 64>;
std::uint64_t get(const packet& p, unsigned offset, unsigned bytes) {
    std::uint64_t result = 0;
    for (unsigned i = 0; i < bytes; ++i) { result |= std::uint64_t(p[offset + i]) << (8 * i); }
    return result;
}
void put(packet& p, unsigned offset, std::uint64_t value, unsigned bytes) {
    for (unsigned i = 0; i < bytes; ++i) { p[offset + i] = value >> (8 * i); }
    return;
}
packet request(unsigned op, std::uint64_t session, unsigned id) {
    packet p{}; std::memcpy(p.data(), "SVC1", 4); p[4] = op; put(p, 8, session, 8); put(p, 16, id, 4); return p;
}
int control(hal::uvc_event_handler& h, hal::uvc_control_target target, hal::uvc_control_query query, packet& p, std::size_t size) {
    return h.control(target, query, p.data(), size);
}
}
int main()
{
    application app;
    auto backend = std::make_unique<device>(); auto* usb = backend.get();
    sx_app::uvc_protocol_adapter service(app, std::move(backend)); check(service.prepareUvc() == 0);
    auto& h = *usb->handler;
    using T = hal::uvc_control_target; using Q = hal::uvc_control_query;
    packet p{};
    check(control(h, T::vendor, Q::length, p, 2) == 0 && p[0] == 64 && p[1] == 0);
    check(control(h, T::vendor, Q::current, p, 63) == hal::CONTROL_INVALID_ARGUMENT);
    check(control(h, T::auto_exposure, Q::resolution, p, 1) == 0 && p[0] == 9);
    check(control(h, T::exposure_time, Q::current, p, 4) == 0 && get(p, 0, 4) == 123);
    check(control(h, T::exposure_time, Q::maximum, p, 4) == 0 && get(p, 0, 4) == 333);
    p[0] = 2; const auto count = app.camera.size();
    check(control(h, T::auto_exposure, Q::set, p, 1) == hal::CONTROL_INVALID_ARGUMENT && app.camera.size() == count);
    p[0] = 1; check(control(h, T::auto_exposure, Q::set, p, 1) == 0 && !app.camera.back().auto_exposure);
    p = {}; put(p, 0, 42, 4);
    check(control(h, T::exposure_time, Q::set, p, 4) == 0 && app.camera.back().exposure_us == 4200);
    put(p, 0, UINT32_MAX, 4); check(control(h, T::exposure_time, Q::set, p, 4) == hal::CONTROL_INVALID_ARGUMENT);
    app.camera_result = hal::CONTROL_WOULD_BLOCK;
    check(control(h, T::exposure_time, Q::current, p, 4) == hal::CONTROL_WOULD_BLOCK);
    p = request(0, 0, 1); check(control(h, T::vendor, Q::set, p, 64) == 0);
    check(control(h, T::vendor, Q::current, p, 64) == 0); const auto session = get(p, 8, 8); check(session != 0);
    p = request(8, session, 2); check(control(h, T::vendor, Q::set, p, 64) == 0);
    p = request(9, session, 3); put(p, 20, std::uint16_t(-1000), 2); put(p, 26, 400, 2);
    check(control(h, T::vendor, Q::set, p, 64) == 0 && app.gimbal.back().token == 123 && app.gimbal.back().yaw == -1.f && app.gimbal.back().sequence == 1);
    const auto submitted = app.gimbal.size();
    check(control(h, T::vendor, Q::set, p, 64) == 0 && app.gimbal.size() == submitted); // replay does not renew
    p[20] = 0; check(control(h, T::vendor, Q::set, p, 64) == hal::CONTROL_INVALID_ARGUMENT);
    p = request(9, session, 2); check(control(h, T::vendor, Q::set, p, 64) == hal::CONTROL_INVALID_ARGUMENT);
    p = request(9, session + 1, 4); check(control(h, T::vendor, Q::set, p, 64) == hal::CONTROL_INVALID_STATE);
    p = request(9, session, 4); put(p, 26, 1001, 2); check(control(h, T::vendor, Q::set, p, 64) == 0);
    check(control(h, T::vendor, Q::current, p, 64) == 0 && std::int32_t(get(p, 20, 4)) == hal::CONTROL_INVALID_ARGUMENT && app.gimbal.size() == submitted);
    p = request(12, session, 5); check(control(h, T::vendor, Q::set, p, 64) == 0);
    check(app.gimbal.back().operation == sx_app::app_gimbal_operation::turn_back);
    const auto turns_submitted = app.gimbal.size();
    check(control(h, T::vendor, Q::set, p, 64) == 0 && app.gimbal.size() == turns_submitted);
    p = request(8, session, 6); check(control(h, T::vendor, Q::set, p, 64) == 0);
    app.snapshot.camera.board_recording_supported = true;
    app.snapshot.camera.board_recording.state = hal::av_recording_state::recording;
    app.snapshot.camera.board_recording.active = true;
    app.snapshot.camera.board_recording.video_frames = 72;
    app.camera_result = 0; app.camera_pending = true;
    const auto before_board = app.camera.size(), before_gimbal = app.gimbal.size();
    p = request(13, session, 7); check(control(h, T::vendor, Q::set, p, 64) == 0);
    check(app.camera.back().operation == sx_app::camera_operation::start_board_recording);
    check(app.camera.size() == before_board + 1 && app.gimbal.size() == before_gimbal);
    check(control(h, T::vendor, Q::set, p, 64) == 0 && app.camera.size() == before_board + 1);
    check(control(h, T::vendor, Q::current, p, 64) == 0 && get(p, 32, 8) == 0);
    check(get(p, 44, 4) & (1u << 8)); check(get(p, 48, 4) == 2 && get(p, 56, 4) == 72);
    app.camera_pending = false;
    p = request(15, session, 8); check(control(h, T::vendor, Q::set, p, 64) == 0);
    check(control(h, T::vendor, Q::current, p, 64) == 0 && get(p, 32, 8) == before_board + 1);
    check(app.camera.size() == before_board + 1); // 状态轮询不重复执行，也不排队。
    p = request(14, session, 9); check(control(h, T::vendor, Q::set, p, 64) == 0);
    check(app.camera.back().operation == sx_app::camera_operation::stop_board_recording);
    p = request(16, session, 10); check(control(h, T::vendor, Q::set, p, 64) == hal::CONTROL_INVALID_ARGUMENT);
    h.control_disconnected(); check(app.gimbal.back().operation == sx_app::app_gimbal_operation::relinquish && app.gimbal.back().token == 123);
    p = request(9, session, 5); check(control(h, T::vendor, Q::set, p, 64) == hal::CONTROL_INVALID_STATE);
    p = request(0, 0, 1); p[63] = 1; check(control(h, T::vendor, Q::set, p, 64) == hal::CONTROL_INVALID_ARGUMENT);
    // App独立持有服务后，协议对象可能晚于App销毁；正常退出先归还凭据并结束回调。
    std::unique_ptr<sx_app::uvc_protocol_adapter> late_protocol;
    {
        application transient;
        auto late_backend = std::make_unique<device>();
        auto* late_usb = late_backend.get(); late_usb->disconnect_on_release = true;
        late_protocol = std::make_unique<sx_app::uvc_protocol_adapter>(transient, std::move(late_backend));
        check(late_protocol->prepareUvc() == 0);
        auto hello = request(0, 0, 1);
        check(control(*late_usb->handler, T::vendor, Q::set, hello, 64) == 0 &&
              control(*late_usb->handler, T::vendor, Q::current, hello, 64) == 0);
        auto acquire = request(8, get(hello, 8, 8), 2);
        check(control(*late_usb->handler, T::vendor, Q::set, acquire, 64) == 0);
        late_protocol->beginReleaseUvc();
        check(transient.gimbal.back().operation == sx_app::app_gimbal_operation::relinquish &&
              transient.gimbal.back().token == 123);
        const auto returned_leases = transient.gimbal.size();
        check(late_protocol->abort() == 0 && transient.gimbal.size() == returned_leases);
    }
    // 析构及平台重复断连只操作已清空的协议缓存，不调用已销毁的transient。
    late_protocol.reset();
    return 0;
}

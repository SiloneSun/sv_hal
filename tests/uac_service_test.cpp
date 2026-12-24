#include "app/audio/uac_service.h"
#include "app/control/application_control.h"
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <thread>
namespace {
void check(bool value) { if (!value) { std::cerr << "UAC test failed\n"; std::abort(); } return; }
class capture final : public hal::hal_audio_capture {
public:
    hal::audio_config config;
    unsigned starts = 0, stops = 0;
    int set_config(const hal::audio_config& c) override { config = c; return 0; }
    int get_config(hal::audio_config& c) const override { c = config; return 0; }
    int capture_status() const override { return 0; }
    std::int8_t init() override { return 0; }
    std::int8_t deinit() override { return 0; }
    std::int8_t start() override { ++starts; return 0; }
    std::int8_t stop() override { ++stops; return 0; }
protected:
    std::int8_t connect_next(hal::node&, std::uint32_t, std::uint32_t) override { return 0; }
    std::int8_t disconnect_next(hal::node&, std::uint32_t, std::uint32_t) override { return 0; }
};
class sink final : public hal::hal_uac_sink {
public:
    bool fail = false;
    int set_config(const hal::audio_config&) override { return 0; }
    hal::audio_stream_status stream_status() const override { return {}; }
    std::int8_t init() override { return 0; }
    std::int8_t deinit() override { return 0; }
    std::int8_t start() override { return fail ? hal::CONTROL_IO_ERROR : 0; }
    std::int8_t stop() override { return 0; }
};
class factory final : public hal::node_factory {
public:
    std::shared_ptr<capture> source;
    bool fail_sink = false;
    std::int32_t query_node_support(hal::HW_TYPE type, hal::node_id id) const override
    { return id == 0 && (type == hal::HW_TYPE_AUDIO_CAPTURE || type == hal::HW_TYPE_UAC_SINK) ? 0 : hal::CONTROL_UNSUPPORTED; }
protected:
    hal::node_creation_result create_node(hal::HW_TYPE type, hal::node_id) override {
        if (type == hal::HW_TYPE_AUDIO_CAPTURE) { source = std::make_shared<capture>(); return {0, source}; }
        auto out = std::make_shared<sink>(); out->fail = fail_sink; return {0, out};
    }
};
class usb final : public hal::uac_device {
public:
    hal::uac_event_handler* handler = nullptr;
    std::thread callback;
    std::atomic<bool> entered{false}, done{false};
    int result = 99;
    int state = hal::CONTROL_INVALID_STATE;
    int prepare(hal::uac_event_handler& h, const hal::audio_config&) override { handler = &h; state = 0; return 0; }
    int preparation_status() const override { return state; }
    void request_release() override { return; }
    int release() override { if (callback.joinable()) { callback.join(); } state = hal::CONTROL_INVALID_STATE; return 0; }
    void host(bool start) {
        entered = done = false;
        callback = std::thread([this, start] { entered = true; result = start ? handler->start_audio({}) : handler->stop_audio(); done = true; return; });
        return;
    }
};
class app final : public sx_app::application_control {
public:
    explicit app(sx_app::uac_service& s) : service(s) {}
    sx_app::uac_service& service;
    sx_app::uac_submission submit(const sx_app::uac_command& c) override { return service.submit(c); }
    std::optional<sx_app::uac_result> query_uac_command_result(std::uint64_t id) const override { return service.query(id); }
    sx_app::submission submit(const sx_app::camera_command&) override { return {}; }
    sx_app::test_submission submit(const sx_app::start_test_command&) override { return {}; }
    bool submit(const sx_app::stop_test_command&) override { return false; }
    sx_app::gimbal_command_reply submit(const sx_app::gimbal_command&) override { return {}; }
    std::optional<sx_app::camera_result> query_camera_command_result(std::uint64_t) const override { return {}; }
    sx_app::camera_control_snapshot query_camera_status() const override { return {}; }
    std::optional<sx_app::test_snapshot> query_test_status() const override { return {}; }
    sx_app::gimbal_snapshot query_gimbal_status() const override { return {}; }
};
void finish_host(sx_app::uac_service& service, usb& device)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!device.done && std::chrono::steady_clock::now() < deadline) { service.tick(); std::this_thread::yield(); }
    check(device.done); device.callback.join(); return;
}
}
int main()
{
    check(hal::audio_config{}.sample_rate == 16000 && hal::valid_audio_config({}));
    hal::audio_config old_rate; old_rate.sample_rate = 48000;
    check(!hal::valid_audio_config(old_rate));
    factory f; hal::pipeline graph; check(graph.init() == 0);
    auto backend = std::make_unique<usb>(); auto* device = backend.get();
    sx_app::uac_service service(f, graph, std::move(backend));
    app application(service);
    sx_app::uac_service_scope scope(service);
    check(service.prepare(application, {}) == 0);
    check(service.prepare(application, {}) == 0);
    check(!graph.get_feature_status("uac").exists && !f.source); // 框架准备不采集。
    check(service.submit({sx_app::uac_operation::start, old_rate}).status == hal::CONTROL_UNSUPPORTED);
    check(graph.prepare_uac(f, old_rate) == hal::CONTROL_UNSUPPORTED && !f.source);
    device->host(true); finish_host(service, *device);
    check(device->result == 0 && service.snapshot().running && f.source->starts == 1);
    hal::audio_config mono; mono.channels = 1;
    check(graph.prepare_uac(f, mono) == hal::CONTROL_RESOURCE_BUSY);
    const auto shared = f.source;
    check(graph.prepare_feature("future_recording_audio", [&](hal::pipeline::resource_request& r) {
        return r.acquire_node(hal::HW_TYPE_AUDIO_CAPTURE, 0, [&] { return hal::node_creation_result{0, shared}; });
    }) == 0);
    check(graph.start_feature("future_recording_audio") == 0 && shared->starts == 1);
    device->host(false); finish_host(service, *device);
    check(device->result == 0 && !graph.get_feature_status("uac").exists && shared->stops == 0);
    check(graph.get_feature_status("future_recording_audio").running);
    f.fail_sink = true;
    device->host(true); finish_host(service, *device);
    check(device->result == hal::CONTROL_IO_ERROR && graph.get_feature_status("future_recording_audio").running);
    check(!graph.get_feature_status("uac").exists && shared->stops == 0);
    f.fail_sink = false;
    // 不推进tick，release须唤醒尚在等App命令的SDK回调，然后再join。
    device->host(true);
    while (!device->entered) { std::this_thread::yield(); }
    check(service.release() == 0 && device->done && device->result == hal::CONTROL_INVALID_STATE);
    check(!graph.get_feature_status("uac").exists && graph.get_feature_status("future_recording_audio").running);
    check(graph.release_feature("future_recording_audio") == 0 && shared->stops == 1);
    check(service.submit({}).status == hal::CONTROL_INVALID_STATE);
    check(service.prepare(application, {}) == 0);
    for (unsigned i = 0; i < 8; ++i) { check(service.submit({}).status == 0); }
    check(service.submit({}).status == hal::CONTROL_WOULD_BLOCK);
    service.tick();
    check(service.submit({}).status == 0); // 执行后恢复队列容量。
    check(service.release() == 0 && graph.deinit() == 0);
    return 0;
}

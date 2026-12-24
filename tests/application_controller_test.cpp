#include "app/control/application_controller.h"
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <thread>
#include <stdexcept>
namespace {
void check(bool value) { if (!value) { std::abort(); } return; }
class camera_endpoint final : public sx_app::camera_control {
public:
    sx_app::submission submit(const sx_app::camera_command&) override { ++calls; return {sx_app::submission_status::accepted, 42}; }
    std::optional<sx_app::camera_result> query(std::uint64_t id) const override {
        if (id != 42) { return std::nullopt; }
        sx_app::camera_result result; result.id = id; return result;
    }
    sx_app::camera_control_snapshot query_status() const override { return {}; }
    unsigned calls{0};
};
class audio_endpoint final : public sx_app::uac_control {
public:
    unsigned calls = 0;
    sx_app::uac_submission submit(const sx_app::uac_command&) override { ++calls; return {0, 73}; }
    std::optional<sx_app::uac_result> query(std::uint64_t id) const override
    { if (id != 73) { return std::nullopt; } return sx_app::uac_result{73, true, 0}; }
    sx_app::uac_snapshot snapshot() const override { sx_app::uac_snapshot s; s.supported = true; return s; }
};
class test_endpoint final : public sx_app::test_control {
public:
    sx_app::test_submission start_test(const sx_app::test_config&) override {
        ++starts;
        if (throw_start) { throw std::runtime_error("test submission failure"); }
        if (block_start) { waitForRelease(); }
        return {sx_app::test_submission_status::accepted, 9};
    }
    bool stop_test(std::uint64_t id) override { if (block_stop) { waitForRelease(); } return id == 9; }
    void waitForRelease() {
        waiting = true;
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (!release && std::chrono::steady_clock::now() < until) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        waiting = false; return;
    }
    sx_app::test_snapshot test_status() const override { sx_app::test_snapshot value; value.id = 9; return value; }
    std::atomic<unsigned> starts{0};
    std::atomic<bool> block_start{false}, block_stop{false}, waiting{false}, release{false}, throw_start{false};
};
class device final : public hal::gimbal_hal {
public:
    hal::gimbal_capabilities capabilities() const override { return {}; }
    hal::query_gimbal_status status() const override { return state; }
    int initialize() override { state.initialized = true; ++initializations; return 0; }
    int deinitialize() override { state.initialized = false; return 0; }
    int enable_motors(bool value) override { state.motors_known = true; state.motors_enabled = value; return 0; }
    int set_velocity(const hal::gimbal_velocity& speed) override {
        yaw = speed.yaw; ++moves; entered = true;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
        while (block_move && !allow_move && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return 0;
    }
    int stop_motion() override { state.stop_acknowledged = true; ++stops; return 0; }
    int refresh_status() override { ++refreshes; return 0; }
    int recenter() override { ++centers; return 0; }
    hal::query_gimbal_status state;
    std::atomic<unsigned> initializations{0}, moves{0}, stops{0}, centers{0}, refreshes{0};
    std::atomic<bool> block_move{false}, entered{false}, allow_move{false};
    std::atomic<float> yaw{0};
};
void await(sx_app::application_control& app, std::uint64_t id)
{
    check(id != 0);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (app.query_gimbal_status().completed_id != id && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    check(app.query_gimbal_status().completed_id == id && app.query_gimbal_status().completed_status == 0); return;
}
}
int main()
{
    using namespace sx_app;
    camera_endpoint camera; test_endpoint tests;
    {
        // 不提供任何模块也能构造/查询；start之前不接受提交。
        application_controller empty;
        check(empty.submit(camera_command{}).status == submission_status::closed);
        check(empty.submit(gimbal_command{}).status == hal::CONTROL_INVALID_STATE);
        check(!empty.query_camera_command_result(42) && !empty.query_test_status());
        check(!empty.query_camera_status().accepting && empty.query_camera_status().state_query_status == hal::CONTROL_UNSUPPORTED);
        check(!empty.query_gimbal_status().supported && !empty.query_uac_status().supported);
        check(empty.start() == 0 && empty.start() == 0);
        check(empty.submit(camera_command{}).status == submission_status::closed);
        check(empty.submit(gimbal_command{}).status == hal::CONTROL_UNSUPPORTED);
        check(empty.submit(uac_command{}).status == hal::CONTROL_UNSUPPORTED);
        check(empty.submit(start_test_command{}).status == test_submission_status::unavailable);
        check(!empty.submit(stop_test_command{1}));
        empty.close(); empty.close();
        check(empty.start() == hal::CONTROL_INVALID_STATE);
        check(empty.push_camera(camera) == hal::CONTROL_INVALID_STATE);
    }
    {
        // 初始化入口可逐项接入，旧入口不能被另一对象覆盖。
        camera_endpoint another_camera;
        audio_endpoint audio, another_audio;
        test_endpoint another_test;
        application_controller assembling;
        check(assembling.push_camera(camera) == 0 && assembling.push_camera(camera) == 0);
        check(assembling.push_camera(another_camera) == hal::CONTROL_RESOURCE_BUSY);
        check(assembling.push_tests(tests) == 0 && assembling.push_tests(another_test) == hal::CONTROL_RESOURCE_BUSY);
        check(assembling.push_uac(audio) == 0 && assembling.push_uac(another_audio) == hal::CONTROL_RESOURCE_BUSY);
        check(assembling.push_gimbal(nullptr) == hal::CONTROL_INVALID_ARGUMENT);
        std::thread foreign([&] {
            check(assembling.push_camera(camera) == hal::CONTROL_INVALID_STATE);
            check(assembling.start() == hal::CONTROL_INVALID_STATE);
            return;
        });
        foreign.join();
        check(assembling.start() == 0);
        check(assembling.push_camera(camera) == hal::CONTROL_INVALID_STATE);
        check(assembling.push_tests(tests) == hal::CONTROL_INVALID_STATE);
        check(assembling.push_uac(audio) == hal::CONTROL_INVALID_STATE);
        for (auto module : {application_controller::capability::camera, application_controller::capability::tests,
                            application_controller::capability::gimbal, application_controller::capability::uac}) {
            check(assembling.revoke(module) == hal::CONTROL_UNSUPPORTED);
        }
        check(assembling.query_uac_status().supported); // 预留撤销无副作用。
    }
    {
        audio_endpoint audio;
        application_controller controller;
        check(controller.push_camera(camera) == 0 && controller.push_uac(audio) == 0 && controller.start() == 0);
        application_control& endpoint = controller;
        check(endpoint.submit(uac_command{}).id == 73 && audio.calls == 1);
        check(endpoint.query_uac_command_result(73)->completed && endpoint.query_uac_status().supported);
        check(!endpoint.query_uac_command_result(74));
        controller.close();
        check(endpoint.submit(uac_command{}).status == hal::CONTROL_INVALID_STATE && audio.calls == 1);
        check(endpoint.query_uac_command_result(73)->status == 0); // close不清除已发布结果。
    }
    {
        application_controller controller;
        check(controller.push_camera(camera) == 0 && controller.start() == 0);
        check(controller.submit(uac_command{}).status == hal::CONTROL_UNSUPPORTED);
        check(!controller.query_uac_status().supported && !controller.query_uac_command_result(1));
    }
    auto hardware = std::make_unique<device>(); auto* observed = hardware.get();
    application_controller application;
    check(application.push_camera(camera) == 0 && application.push_tests(tests) == 0 &&
          application.push_gimbal(std::move(hardware)) == 0 && application.start() == 0);
    application_control& app = application; // 模拟HTTP/HID/IPC，仅使用App协议入口。
    check(observed->initializations == 0);
    check(app.submit(camera_command{}).id == 42 && camera.calls == 1);
    check(app.query_camera_command_result(42)->id == 42);
    check(app.submit(start_test_command{}).id == 9 && tests.starts == 1);
    check(app.submit(stop_test_command{9}) && !app.submit(stop_test_command{10}));
    check(app.query_test_status()->id == 9);
    gimbal_command command; command.operation = app_gimbal_operation::initialize;
    auto result = app.submit(command); check(result.status == 0); await(app, result.id);
    command.operation = app_gimbal_operation::enable;
    result = app.submit(command); await(app, result.id);
    command.operation = app_gimbal_operation::acquire;
    result = app.submit(command); check(result.status == 0 && result.token != 0);
    command.token = result.token; command.operation = app_gimbal_operation::input;
    command.sequence = 1; command.yaw = 1; command.speed = 0.5f;
    check(app.submit(command).status == 0);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    while (!observed->moves && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    check(observed->moves && observed->yaw == 0.5f && camera.calls == 1);
    command.operation = app_gimbal_operation::relinquish; check(app.submit(command).status == 0);
    command.operation = app_gimbal_operation::input; ++command.sequence; check(app.submit(command).status != 0);
    command.operation = app_gimbal_operation::stop; result = app.submit(command); await(app, result.id);
    command.operation = app_gimbal_operation::recenter; result = app.submit(command); await(app, result.id);
    check(observed->centers == 1);
    command.operation = app_gimbal_operation::refresh; result = app.submit(command); await(app, result.id);
    check(observed->refreshes == 1);
    command.operation = static_cast<app_gimbal_operation>(1000);
    check(app.submit(command).status == hal::CONTROL_INVALID_ARGUMENT);
    command.operation = app_gimbal_operation::relinquish; command.token = 0;
    check(app.submit(command).status == hal::CONTROL_INVALID_ARGUMENT);
    // 模拟串口执行在途：App入口不能等待它，仍能接收相机和停止命令。
    command.operation = app_gimbal_operation::acquire; result = app.submit(command); check(result.token != 0);
    command.token = result.token; command.sequence = 1; command.operation = app_gimbal_operation::input;
    observed->block_move = true; observed->entered = false;
    check(app.submit(command).status == 0);
    const auto entered_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    while (!observed->entered && std::chrono::steady_clock::now() < entered_deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    check(observed->entered);
    check(app.submit(camera_command{}).status == submission_status::accepted && !observed->allow_move);
    command.operation = app_gimbal_operation::stop;
    result = app.submit(command); check(result.status == 0);
    command.operation = app_gimbal_operation::input; ++command.sequence;
    check(app.submit(command).status != 0);
    observed->allow_move = true; await(app, result.id);
    // 测试接口模拟等待慢SD卡：不能占用App全局锁拖住独立云台业务。
    for (const bool starting : {true, false}) {
        tests.block_start = starting; tests.block_stop = !starting; tests.release = false;
        std::thread pending_test([&app, starting] {
            if (starting) { check(app.submit(start_test_command{}).status == test_submission_status::accepted); }
            else { check(app.submit(stop_test_command{9})); }
            return;
        });
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(1);
        while (!tests.waiting && std::chrono::steady_clock::now() < until) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(tests.waiting);
        command.operation = app_gimbal_operation::stop;
        result = app.submit(command); check(result.status == 0 && tests.waiting);
        await(app, result.id); check(tests.waiting);
        tests.release = true; pending_test.join();
    }
    tests.block_start = false; tests.block_stop = false;
    tests.throw_start = true;
    bool caught = false;
    try { app.submit(start_test_command{}); }
    catch (const std::runtime_error&) { caught = true; }
    check(caught); tests.throw_start = false;
    application.close(); // 异常展开也必须归还提交计数，否则这里无法结束。

    check(app.submit(camera_command{}).status == submission_status::closed);
    check(app.submit(start_test_command{}).status == test_submission_status::unavailable);
    check(!app.submit(stop_test_command{9}));
    check(app.submit(command).status != 0 && !app.query_gimbal_status().accepting);
    check(camera.calls == 2); // 关闭App入口不代替主线程清理相机/测试。
    application_controller unsupported;
    check(unsupported.push_camera(camera) == 0 && unsupported.start() == 0);
    check(!unsupported.query_test_status() && !unsupported.query_gimbal_status().supported);
    check(unsupported.submit(command).status == hal::CONTROL_UNSUPPORTED);
    {
        camera_endpoint camera; test_endpoint tests;
        auto closing_device = std::make_unique<device>(); auto* observed = closing_device.get();
        application_controller app;
        check(app.push_camera(camera) == 0 && app.push_tests(tests) == 0 &&
              app.push_gimbal(std::move(closing_device)) == 0 && app.start() == 0);
        gimbal_command initialize; initialize.operation = app_gimbal_operation::initialize;
        const auto initialized = app.submit(initialize); await(app, initialized.id);
        const unsigned previous_stops = observed->stops;
        tests.block_start = true;
        std::thread in_flight([&app] { check(app.submit(start_test_command{}).status == test_submission_status::accepted); return; });
        auto until = std::chrono::steady_clock::now() + std::chrono::seconds(1);
        while (!tests.waiting && std::chrono::steady_clock::now() < until) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(tests.waiting);
        std::atomic<bool> closed{false};
        std::thread shutdown([&app, &closed] { app.close(); closed = true; return; });
        until = std::chrono::steady_clock::now() + std::chrono::seconds(1);
        while ((app.query_camera_status().accepting || observed->stops == previous_stops) && std::chrono::steady_clock::now() < until) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(!app.query_camera_status().accepting && observed->stops > previous_stops);
        check(tests.waiting && !closed); // 云台已请求停止，但close仍须等在途提交结束。
        check(app.submit(camera_command{}).status == submission_status::closed);
        tests.release = true; in_flight.join(); shutdown.join(); check(closed);
    }
    return 0;
}

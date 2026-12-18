#ifndef SV_HAL_HID_TEST_ENDPOINT_H
#define SV_HAL_HID_TEST_ENDPOINT_H
#include "app/control/application_control.h"
#include <atomic>
// 只替代App边界，不提供camera/gimbal/HAL对象给协议层。
class hid_test_endpoint final : public sx_app::application_control {
public:
    std::atomic<unsigned> camera_calls{0}, gimbal_calls{0}, releases{0};
    sx_app::gimbal_command last;
    sx_app::camera_control_snapshot camera_state;
    sx_app::gimbal_snapshot gimbal_state;
    hid_test_endpoint() {
        camera_state.camera.sensor = hal::sensor_mode{1728, 3072, 30, 1};
        gimbal_state.supported = true; gimbal_state.accepting = true;
    }
    sx_app::submission submit(const sx_app::camera_command&) override { ++camera_calls; return {sx_app::submission_status::accepted, 42}; }
    sx_app::test_submission submit(const sx_app::start_test_command&) override { return {}; }
    bool submit(const sx_app::stop_test_command&) override { return false; }
    sx_app::gimbal_command_reply submit(const sx_app::gimbal_command& command) override {
        ++gimbal_calls; last = command;
        if (command.operation == sx_app::app_gimbal_operation::acquire) { return {0, 0, 55}; }
        if (command.operation == sx_app::app_gimbal_operation::relinquish) { ++releases; return {0, 0, 0}; }
        return {0, 7, 0};
    }
    std::optional<sx_app::camera_result> query_camera_command_result(std::uint64_t id) const override {
        if (id != 42) { return std::nullopt; }
        sx_app::camera_result value; value.id = id; value.state = sx_app::request_state::completed; value.camera_status = 0; return value;
    }
    sx_app::camera_control_snapshot query_camera_status() const override { return camera_state; }
    std::optional<sx_app::test_snapshot> query_test_status() const override { return std::nullopt; }
    sx_app::gimbal_snapshot query_gimbal_status() const override { return gimbal_state; }
};
#endif

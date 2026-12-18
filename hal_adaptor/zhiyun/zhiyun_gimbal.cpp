#include "zhiyun_gimbal.h"
#include <cmath>
#include <utility>
namespace hal_adaptor {
using namespace bsp_308g::zhiyun;
zhiyun_gimbal::zhiyun_gimbal(std::string device, unsigned timeout_ms)
    : path(std::move(device)), timeout(timeout_ms) {}
zhiyun_gimbal::~zhiyun_gimbal() { deinitialize(); }
hal::gimbal_capabilities zhiyun_gimbal::capabilities() const
{
    hal::gimbal_capabilities result;
    result.turn_back = true;
    return result;
}
hal::gimbal_status zhiyun_gimbal::status() const
{
    std::lock_guard<std::mutex> lock(mutex); return state;
}
int zhiyun_gimbal::exchange(std::uint16_t command, std::uint16_t parameter, std::uint16_t& reply)
{
    const int result = serial.transact(command, parameter, reply);
    state.last_status = result;
    if (result) {
        state.link_fault = true; state.motors_known = false; state.stop_acknowledged = false;
    }
    return result;
}
int zhiyun_gimbal::initialize()
{
    std::lock_guard<std::mutex> lock(mutex);
    if (state.initialized) { return hal::CONTROL_INVALID_STATE; }
    int result = serial.open_port(path, timeout);
    if (result) { state.last_status = result; return result; }
    state = {}; state.initialized = true;
    std::uint16_t power = 0, errors = 0;
    result = exchange(kPowerStatus, 0, power);
    if (!result) { result = exchange(kErrorStatus, 0, errors); }
    if (result) {
        // 设备可能仍保留上次异常退出前的速度；查询失败也须在关串口前尽力清零。
        serial.emergency_zero();
        serial.close_port(); state.initialized = false; return result;
    }
    state.motors_known = power == 0 || power == 1;
    state.motors_enabled = power == 1;
    state.device_fault = errors != 0;
    return 0;
}
int zhiyun_gimbal::refresh_status()
{
    std::lock_guard<std::mutex> lock(mutex);
    if (!state.initialized || state.link_fault) { return hal::CONTROL_INVALID_STATE; }
    std::uint16_t power = 0, errors = 0;
    int result = exchange(kPowerStatus, 0, power);
    if (!result) { result = exchange(kErrorStatus, 0, errors); }
    if (!result) {
        state.motors_known = power == 0 || power == 1;
        state.motors_enabled = power == 1; state.device_fault = errors != 0;
    } else {
        // HAL可被非Web调用；查询失败不能让此前成功设置的手动速度继续保持。
        stop_locked();
    }
    return result;
}
int zhiyun_gimbal::stop_locked()
{
    if (!state.initialized) { return hal::CONTROL_INVALID_STATE; }
    state.stop_acknowledged = false;
    if (state.link_fault) { return serial.emergency_zero(); }
    int first_error = 0;
    for (const auto axis : {kYawSpeed, kPitchSpeed, kRollSpeed}) {
        std::uint16_t reply = 0;
        const int result = exchange(axis, 2048, reply);
        if (!first_error) { first_error = result; }
        if (result) { serial.emergency_zero(); break; }
    }
    state.stop_acknowledged = first_error == 0;
    return first_error;
}
int zhiyun_gimbal::stop_motion()
{
    std::lock_guard<std::mutex> lock(mutex); return stop_locked();
}
int zhiyun_gimbal::deinitialize()
{
    std::lock_guard<std::mutex> lock(mutex);
    if (!state.initialized) { return 0; }
    // 通信释放前尽力停速，不发送折叠/物理断电命令。
    const int result = stop_locked();
    serial.close_port(); state.initialized = false; state.motors_known = false;
    state.last_status = result;
    return result;
}
int zhiyun_gimbal::enable_motors(bool enabled)
{
    std::lock_guard<std::mutex> lock(mutex);
    if (!state.initialized || state.link_fault) { return hal::CONTROL_INVALID_STATE; }
    // 即使绕过app直接调用HAL，也先清除旧手动速度。
    int result = stop_locked();
    std::uint16_t reply = 0;
    if (!result) { result = exchange(enabled ? kEnable : kDisable, enabled ? 0xaa55 : 0x55aa, reply); }
    // 电机动作可能异步完成；只记录命令应答，不把它当作物理完成。
    state.motors_known = false;
    if (!result) {
        result = exchange(kPowerStatus, 0, reply);
        if (!result) { state.motors_known = reply == 0 || reply == 1; state.motors_enabled = reply == 1; }
    }
    if (result) { stop_locked(); }
    return result;
}
int zhiyun_gimbal::set_velocity(const hal::gimbal_velocity& speed)
{
    std::lock_guard<std::mutex> lock(mutex);
    for (const auto value : {speed.yaw, speed.pitch, speed.roll}) {
        if (!std::isfinite(value) || value < -1 || value > 1) { return hal::CONTROL_INVALID_ARGUMENT; }
    }
    if (!state.initialized || state.link_fault || !state.motors_known || !state.motors_enabled) {
        return hal::CONTROL_INVALID_STATE;
    }
    state.stop_acknowledged = false;
    const std::uint16_t commands[]{kYawSpeed, kPitchSpeed, kRollSpeed};
    const float values[]{speed.yaw, speed.pitch, speed.roll};
    for (unsigned i = 0; i < 3; ++i) {
        std::uint16_t reply = 0;
        const int result = exchange(commands[i], encode_speed(values[i]), reply);
        if (result) { stop_locked(); return result; }
    }
    return 0;
}
int zhiyun_gimbal::recenter()
{
    std::lock_guard<std::mutex> lock(mutex);
    return change_heading_locked(kRecenterParameter);
}
int zhiyun_gimbal::turn_back()
{
    std::lock_guard<std::mutex> lock(mutex);
    return change_heading_locked(kTurnBackParameter);
}
int zhiyun_gimbal::change_heading_locked(std::uint16_t parameter)
{
    if (!state.initialized || state.link_fault || !state.motors_known || !state.motors_enabled) {
        return hal::CONTROL_INVALID_STATE;
    }
    int result = stop_locked();
    std::uint16_t reply = 0;
    if (!result) { result = exchange(kCenter, parameter, reply); }
    state.stop_acknowledged = false; // 回中/回头可产生机械运动。
    if (result) { stop_locked(); }
    return result;
}
}

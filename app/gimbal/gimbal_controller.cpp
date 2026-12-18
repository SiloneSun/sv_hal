#include "gimbal_controller.h"
#include "utils/logging.h"
#include <cmath>
#include <stdexcept>
#include <utility>
namespace sx_app {
namespace {
bool valid_unit(float value) { return std::isfinite(value) && value >= -1 && value <= 1; }
}
gimbal_controller::gimbal_controller(std::unique_ptr<hal::gimbal_hal> device, gimbal_timing timing)
    : hardware(std::move(device))
{
    if (timing.update_ms < 10 || timing.update_ms > 1000 || timing.input_timeout_ms <= timing.update_ms ||
        timing.input_timeout_ms > 5000) { throw std::invalid_argument("invalid gimbal timing"); }
    state.timing = timing; state.supported = static_cast<bool>(hardware);
    if (hardware) {
        state.capabilities = hardware->capabilities(); state.accepting = true;
        worker = std::thread(&gimbal_controller::run, this);
    }
}
gimbal_controller::~gimbal_controller() { close(); }
void gimbal_controller::revoke_locked()
{
    token = 0; has_input = false; state.owned = false; ++generation;
    return;
}
gimbal_submission gimbal_controller::submit(gimbal_operation operation)
{
    std::lock_guard<std::mutex> lock(mutex);
    if (!state.accepting) { return {hal::CONTROL_UNSUPPORTED, 0}; }
    if (operation < gimbal_operation::initialize || operation > gimbal_operation::turn_back) {
        return {hal::CONTROL_INVALID_ARGUMENT, 0};
    }
    if (operation == gimbal_operation::turn_back && !state.capabilities.turn_back) { return {hal::CONTROL_UNSUPPORTED, 0}; }
    if (operation == gimbal_operation::recenter && !state.capabilities.recenter) { return {hal::CONTROL_UNSUPPORTED, 0}; }
    if (operation != gimbal_operation::stop && (pending || state.busy)) { return {hal::CONTROL_WOULD_BLOCK, 0}; }
    // 停止撤销尚未执行的离散请求；在途事务返回后先处理停止。
    if (pending) { state.cancelled_id = pending->id; }
    if (token || has_input) { stop_pending = true; }
    revoke_locked();
    pending = request{operation, ++next_id}; state.busy = true;
    changed.notify_one();
    return {0, next_id};
}
std::uint64_t gimbal_controller::acquire()
{
    std::lock_guard<std::mutex> lock(mutex);
    if (!state.accepting || state.busy || stop_pending || token || state.stop_unconfirmed ||
        !state.device.initialized || state.device.link_fault || !state.device.motors_known || !state.device.motors_enabled) { return 0; }
    token = ++next_token; last_sequence = 0; ++generation;
    state.owned = true; has_input = false;
    expires = std::chrono::steady_clock::now() + std::chrono::milliseconds(state.timing.input_timeout_ms);
    next_update = std::chrono::steady_clock::now();
    changed.notify_one(); return token;
}
int gimbal_controller::input(std::uint64_t owner, std::uint64_t sequence, const hal::gimbal_velocity& axes, float speed)
{
    if (!valid_unit(axes.yaw) || !valid_unit(axes.pitch) || !valid_unit(axes.roll) ||
        !std::isfinite(speed) || speed < 0 || speed > 1) { return hal::CONTROL_INVALID_ARGUMENT; }
    std::lock_guard<std::mutex> lock(mutex);
    if (!state.accepting || owner == 0 || owner != token || sequence <= last_sequence ||
        std::chrono::steady_clock::now() >= expires) { return hal::CONTROL_INVALID_STATE; }
    if ((!state.capabilities.yaw && axes.yaw != 0) || (!state.capabilities.pitch && axes.pitch != 0) ||
        (!state.capabilities.roll && axes.roll != 0)) { return hal::CONTROL_UNSUPPORTED; }
    desired = {axes.yaw * speed, axes.pitch * speed, axes.roll * speed};
    last_sequence = sequence; has_input = true;
    expires = std::chrono::steady_clock::now() + std::chrono::milliseconds(state.timing.input_timeout_ms);
    changed.notify_one(); return 0;
}
void gimbal_controller::relinquish(std::uint64_t owner)
{
    std::lock_guard<std::mutex> lock(mutex);
    if (owner && token == owner) { revoke_locked(); stop_pending = true; changed.notify_one(); }
    return;
}
gimbal_snapshot gimbal_controller::snapshot() const
{
    std::lock_guard<std::mutex> lock(mutex); return state;
}
int gimbal_controller::execute(gimbal_operation operation)
{
    switch (operation) {
    case gimbal_operation::initialize: {
        const int result = hardware->initialize();
        return result ? result : hardware->stop_motion();
    }
    case gimbal_operation::release: return hardware->deinitialize();
    case gimbal_operation::enable: return hardware->enable_motors(true);
    case gimbal_operation::disable: return hardware->enable_motors(false);
    case gimbal_operation::recenter: return hardware->recenter();
    case gimbal_operation::turn_back: return hardware->turn_back();
    case gimbal_operation::stop: return hardware->stop_motion();
    case gimbal_operation::refresh: return hardware->refresh_status();
    }
    return hal::CONTROL_INVALID_ARGUMENT;
}
void gimbal_controller::run()
{
    std::unique_lock<std::mutex> lock(mutex);
    while (!closing) {
        const auto now = std::chrono::steady_clock::now();
        if (token && now >= expires) { revoke_locked(); stop_pending = true; }
        const auto action = pending;
        const bool stop = stop_pending;
        const bool move = token && has_input && now >= next_update && !action && !stop;
        if (!action && !stop && !move) {
            if (token) { changed.wait_until(lock, has_input && next_update < expires ? next_update : expires); }
            else { changed.wait(lock); }
            continue;
        }
        if (action) { pending.reset(); }
        stop_pending = false;
        const auto speed = desired;
        const auto current_generation = generation;
        next_update = now + std::chrono::milliseconds(state.timing.update_ms);
        auto device = state.device;
        lock.unlock();
        int result = 0;
        bool stop_failed = false;
        try {
            if (stop) { result = hardware->stop_motion(); stop_failed = result != 0; }
            if (action) {
                if (!stop_failed || action->operation == gimbal_operation::release ||
                    action->operation == gimbal_operation::stop) { result = execute(action->operation); }
            }
            else if (move) {
                result = hardware->set_velocity(speed);
                if (result) { stop_failed = hardware->stop_motion() != 0; }
            }
            device = hardware->status();
        } catch (...) {
            result = hal::CONTROL_IO_ERROR; stop_failed = true;
            device.link_fault = true; device.motors_known = false; device.stop_acknowledged = false;
        }
        lock.lock();
        state.device = device; state.last_status = result;
        if (action) { state.completed_id = action->id; state.completed_status = result; }
        if (stop || (action && action->operation == gimbal_operation::stop)) {
            state.stop_unconfirmed = stop_failed || result != 0;
        } else if (stop_failed || (result && move)) { state.stop_unconfirmed = true; }
        else if (action && action->operation == gimbal_operation::initialize && result == 0) {
            // 新通信建立不证明此前已停止，须显式停速应答后才能申请移动。
            state.stop_unconfirmed = !device.stop_acknowledged;
        }
        if (result && device.link_fault) { state.stop_unconfirmed = true; }
        if (result || (move && current_generation != generation)) {
            if (move) { stop_pending = true; }
            revoke_locked();
        }
        state.busy = pending.has_value();
        if (result) { SV_LOG_WARN("gimbal", "operation failed: status=%d stop_unconfirmed=%d", result, state.stop_unconfirmed); }
    }
    revoke_locked();
    auto device = state.device;
    lock.unlock();
    int stop_result = 0, release_result = 0;
    try {
        if (hardware->status().initialized) { stop_result = hardware->stop_motion(); }
    } catch (...) { stop_result = hal::CONTROL_IO_ERROR; }
    // 即使停止失败也独立尝试释放通信，保留首先发生的错误。
    try { release_result = hardware->deinitialize(); }
    catch (...) { release_result = hal::CONTROL_IO_ERROR; }
    try { device = hardware->status(); }
    catch (...) { device.link_fault = true; device.motors_known = false; release_result = hal::CONTROL_IO_ERROR; }
    const int result = stop_result ? stop_result : release_result;
    lock.lock(); state.device = device; state.last_status = result;
    if (result) { state.stop_unconfirmed = true; }
    state.busy = false;
    return;
}
void gimbal_controller::close()
{
    {
        std::lock_guard<std::mutex> lock(mutex);
        state.accepting = false; closing = true; revoke_locked(); pending.reset(); changed.notify_one();
    }
    if (worker.joinable()) { worker.join(); }
    return;
}
}

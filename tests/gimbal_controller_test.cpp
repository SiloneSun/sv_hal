#include "app/gimbal/gimbal_controller.h"
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <functional>
#include <limits>
namespace {
void check(bool value) { if (!value) { std::abort(); } return; }
class fake final : public hal::gimbal_hal {
public:
    std::atomic<int> moves{0}, stops{0}, turns{0};
    bool supports_turn_back = true;
    std::atomic<bool> fail{false}, block_move{false}, entered{false}, allow_move{false};
    std::atomic<float> last_yaw{0}, last_pitch{0}, last_roll{0};
    hal::gimbal_capabilities capabilities() const override { hal::gimbal_capabilities result; result.turn_back = supports_turn_back; return result; }
    hal::gimbal_status status() const override { return state; }
    int initialize() override { state.initialized = true; return 0; }
    int deinitialize() override { state.initialized = false; return 0; }
    int enable_motors(bool enabled) override { state.motors_enabled = enabled; state.motors_known = true; return 0; }
    int set_velocity(const hal::gimbal_velocity& value) override {
        ++moves; last_yaw = value.yaw; last_pitch = value.pitch; last_roll = value.roll;
        entered = true;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
        while (block_move && !allow_move && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return fail ? -9 : 0;
    }
    int stop_motion() override { ++stops; state.stop_acknowledged = !fail; return fail ? -9 : 0; }
    int recenter() override { return 0; }
    int turn_back() override { ++turns; return fail ? hal::CONTROL_IO_ERROR : 0; }
    hal::gimbal_status state;
};
void until(const std::function<bool()>& condition)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!condition() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    check(condition()); return;
}
void await(sx_app::gimbal_controller& ctrl, std::uint64_t id)
{
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (ctrl.snapshot().completed_id != id && std::chrono::steady_clock::now() < until) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    check(ctrl.snapshot().completed_id == id); return;
}
}
int main()
{
    {
        auto unsupported = std::make_unique<fake>(); unsupported->supports_turn_back = false;
        sx_app::gimbal_controller controller(std::move(unsupported));
        check(controller.submit(sx_app::gimbal_operation::turn_back).status == hal::CONTROL_UNSUPPORTED);
        controller.close();
    }
    auto device = std::make_unique<fake>(); auto* observed = device.get();
    sx_app::gimbal_controller ctrl(std::move(device), {20, 100});
    auto request = ctrl.submit(sx_app::gimbal_operation::initialize); check(request.status == 0); await(ctrl, request.id);
    request = ctrl.submit(sx_app::gimbal_operation::enable); await(ctrl, request.id);
    const auto lease = ctrl.acquire(); check(lease != 0 && ctrl.acquire() == 0);
    check(ctrl.input(lease, 1, {1, 0, 0}, 0.5f) == 0);
    check(ctrl.input(lease, 1, {1, 0, 0}, 0.5f) != 0); // 重复输入不能续期。
    std::this_thread::sleep_for(std::chrono::milliseconds(180));
    check(observed->moves > 0 && observed->stops > 0 && !ctrl.snapshot().owned);
    check(ctrl.input(lease, 2, {1, 0, 0}, 0.5f) != 0);
    const auto next = ctrl.acquire(); check(next != 0 && next != lease);
    check(ctrl.input(next, 1, {0, 1, 0}, 1) == 0);
    request = ctrl.submit(sx_app::gimbal_operation::stop); check(request.status == 0); await(ctrl, request.id);
    check(ctrl.input(next, 2, {1, 0, 0}, 1) != 0);
    const auto heading_lease = ctrl.acquire(); check(heading_lease != 0);
    request = ctrl.submit(sx_app::gimbal_operation::turn_back); check(request.status == 0); await(ctrl, request.id);
    check(observed->turns == 1 && !ctrl.snapshot().owned);
    check(ctrl.input(heading_lease, 1, {1, 0, 0}, 1) == hal::CONTROL_INVALID_STATE);
    observed->fail = true;
    request = ctrl.submit(sx_app::gimbal_operation::stop); await(ctrl, request.id);
    check(ctrl.snapshot().stop_unconfirmed && ctrl.acquire() == 0);
    ctrl.close();
    {
        auto device = std::make_unique<fake>(); auto* observed = device.get();
        sx_app::gimbal_controller ctrl(std::move(device));
        auto request = ctrl.submit(sx_app::gimbal_operation::initialize); await(ctrl, request.id);
        request = ctrl.submit(sx_app::gimbal_operation::enable); await(ctrl, request.id);
        const auto lease = ctrl.acquire(); check(lease != 0);
        check(ctrl.input(lease, 1, {std::numeric_limits<float>::quiet_NaN(), 0, 0}, 1) != 0);
        observed->block_move = true;
        check(ctrl.input(lease, 1, {1, 0.5f, -1}, 0.5f) == 0);
        until([observed] { return observed->entered.load(); });
        check(observed->last_yaw == 0.5f && observed->last_pitch == 0.25f && observed->last_roll == -0.5f);
        const auto queued = ctrl.submit(sx_app::gimbal_operation::recenter); check(queued.status == 0);
        const auto stop = ctrl.submit(sx_app::gimbal_operation::stop); check(stop.status == 0);
        check(ctrl.snapshot().cancelled_id == queued.id);
        check(ctrl.input(lease, 2, {1, 0, 0}, 1) != 0);
        observed->allow_move = true; await(ctrl, stop.id);
        const int before = observed->moves;
        std::this_thread::sleep_for(std::chrono::milliseconds(120));
        check(observed->moves == before); // 在途速度完成后不会恢复旧摇杆。
        const auto next = ctrl.acquire(); check(next != 0 && next != lease);
        ctrl.relinquish(lease); // 迟到的旧松手不影响新的控制凭据。
        check(ctrl.input(next, 1, {0, 0, 1}, 0.5f) == 0);
        ctrl.relinquish(next);
        until([&ctrl] { return !ctrl.snapshot().owned; });
        ctrl.close(); check(!ctrl.snapshot().accepting);
    }
    {
        auto device = std::make_unique<fake>(); auto* observed = device.get();
        sx_app::gimbal_controller ctrl(std::move(device));
        auto request = ctrl.submit(sx_app::gimbal_operation::initialize); await(ctrl, request.id);
        request = ctrl.submit(sx_app::gimbal_operation::enable); await(ctrl, request.id);
        const auto lease = ctrl.acquire(); observed->block_move = true;
        check(ctrl.input(lease, 1, {1, 0, 0}, 1) == 0);
        until([observed] { return observed->entered.load(); });
        std::thread shutdown([&ctrl] { ctrl.close(); return; });
        until([&ctrl] { return !ctrl.snapshot().accepting; });
        check(ctrl.input(lease, 2, {1, 0, 0}, 1) != 0);
        const int before = observed->stops;
        observed->allow_move = true; shutdown.join();
        check(!ctrl.snapshot().device.initialized && observed->stops > before);
    }
    return 0;
}

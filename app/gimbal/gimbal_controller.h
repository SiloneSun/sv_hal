#ifndef APP_GIMBAL_CONTROLLER_H
#define APP_GIMBAL_CONTROLLER_H
#include "gimbal_control.h"
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
namespace sx_app {
class gimbal_controller final : public gimbal_control {
public:
    explicit gimbal_controller(std::unique_ptr<hal::gimbal_hal> device, gimbal_timing timing = {});
    ~gimbal_controller() override;
    gimbal_submission submit(gimbal_operation operation) override;
    std::uint64_t acquire() override;
    int input(std::uint64_t token, std::uint64_t sequence,
              const hal::gimbal_velocity& axes, float speed) override;
    void relinquish(std::uint64_t token) override;
    gimbal_snapshot snapshot() const override;
    void close(); // 生命周期调用者串行执行；销毁前停止外部访问。
private:
    struct request { gimbal_operation operation; std::uint64_t id; };
    void run();
    int execute(gimbal_operation operation);
    void revoke_locked();
    std::unique_ptr<hal::gimbal_hal> hardware;
    mutable std::mutex mutex;
    std::condition_variable changed;
    std::thread worker;
    gimbal_snapshot state;
    std::optional<request> pending;
    bool closing{false}, stop_pending{false}, has_input{false};
    std::uint64_t next_id{0}, next_token{0}, token{0}, last_sequence{0}, generation{0};
    hal::gimbal_velocity desired;
    std::chrono::steady_clock::time_point expires, next_update;
};
}
#endif

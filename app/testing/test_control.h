#ifndef SX_APP_TEST_CONTROL_H
#define SX_APP_TEST_CONTROL_H

#include <cstdint>
#include <deque>
#include <string>

namespace sx_app {
enum class test_case { preview_cycle, recording_cycle, combined_cycle, monkey, rotation_cycle };
enum class test_state { idle, preparing, running, cleaning, passed, failed, stopped };
struct test_config {
    test_case selected{test_case::preview_cycle};
    std::uint32_t rounds{10};
    std::uint32_t interval_ms{200};
    std::uint32_t active_ms{1000};
    std::uint32_t seed{1}; // Monkey固定种子（允许0），相同候选状态下可重放。
    std::uint32_t operations{100}; // Monkey只按动作数计数，不复用生命周期轮数。
};
struct test_step_result {
    std::uint64_t number{0};
    std::uint32_t round{0};
    std::string operation;
    int status{0};
    std::uint64_t elapsed_ms{0};
    std::uint32_t action_number{0}; // Monkey正文含到时强制停止，初始/最终清理为0。
    std::uint32_t random_state{0};
    bool forced{false}; // 达到录像时限后停止，未消耗随机数。
    std::string before_state;
    std::string after_state;
};
struct test_snapshot {
    std::uint64_t id{0}; // 仅在本进程/控制器寿命内唯一，HTTP另带服务会话。
    test_config config;
    test_state state{test_state::idle};
    bool active{false};
    bool stop_requested{false};
    std::uint32_t completed_rounds{0};
    std::uint32_t completed_operations{0};
    std::uint32_t algorithm_version{0};
    std::uint64_t elapsed_ms{0};
    std::string current_step;
    std::string failure; // 受控错误标识，无任意用户输入。
    int failure_status{0};
    int cleanup_status{0};
    std::deque<test_step_result> recent_steps; // 最多64条；完整过程进入现有轮换日志。
};
enum class test_submission_status { accepted, busy, invalid, unavailable };
struct test_submission {
    test_submission_status status{test_submission_status::unavailable};
    std::uint64_t id{0};
};
// App内部测试调度边界；Web/其他协议通过application_control提交测试命令。
class test_control {
public:
    virtual ~test_control() = default;
    virtual test_submission start_test(const test_config& config) = 0;
    virtual bool stop_test(std::uint64_t id) = 0;
    virtual test_snapshot test_status() const = 0;
};
const char* test_case_name(test_case value);
const char* test_state_name(test_state value);
}
#endif

#ifndef SX_APP_TEST_RUNNER_H
#define SX_APP_TEST_RUNNER_H
#include "test_control.h"
#include "test_recording_files.h"
#include "test_actions.h"
#include "app/control/camera_control.h"
#include <chrono>
#include <mutex>
#include <thread>
#include <vector>

namespace sx_app {
// 所有硬件控制仍由controller主线程处理；HTTP线程只提交/停止/查副本。
// tick与controller.process_one同线程；无测试工作线程，无阻塞等待间隔。
// 销毁前须停止提交，stop_test后持续tick/process_one直到任务结束（见main）。
class test_runner final : public test_control {
public:
    using clock = std::chrono::steady_clock;
    test_runner(camera_control_session& control, const test_recording_files& files,
                const test_action_catalog& actions = camera_test_actions());
    test_submission start_test(const test_config& config) override;
    bool stop_test(std::uint64_t id) override;
    test_snapshot test_status() const override;
    void tick(clock::time_point now = clock::now());
private:
    void begin_cleanup();
    bool choose_monkey_action(clock::time_point now);
    void finish(clock::time_point now);
    void fail(const char* reason, int status);
    bool verify_step(camera_operation operation, const camera_control_snapshot& state) const;
    void record_step(int status, clock::time_point now);
    bool erase_recording(const camera_control_snapshot& state);
    camera_control_session& m_control;
    const test_recording_files& m_files;
    const test_action_catalog& m_actions; // 描述目录寿命须覆盖runner；运行期间不得修改。
    monkey_selector m_selector;
    camera_control_snapshot m_before;
    std::optional<clock::time_point> m_recording_deadline;
    bool m_forced{false};
    const std::thread::id m_owner;
    mutable std::mutex m_mutex;
    test_snapshot m_job;
    std::uint64_t m_next_id{1};
    std::uint64_t m_token{0};
    std::uint64_t m_pending{0};
    std::uint64_t m_step_number{0};
    std::vector<camera_operation> m_script;
    std::size_t m_index{0};
    camera_operation m_operation{camera_operation::stop_preview};
    int m_cleanup_error{0}; // 首次清理错误不能被后续成功重试覆盖。
    bool m_preparing{false};
    bool m_cleaning{false};
    clock::time_point m_started{}, m_submitted{}, m_ready{};
    std::string m_recording_path;
    std::uint64_t m_previous_recording_sequence{0};
};
}
#endif

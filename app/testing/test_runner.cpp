#include "test_runner.h"
#include "utils/logging.h"
#include <limits>

namespace sx_app {
namespace {
constexpr std::size_t kRecentStepCapacity = 64;
constexpr auto kStepTimeout = std::chrono::seconds(30);
using operation = camera_operation;
std::vector<operation> cleanup_steps()
{
    return {operation::stop_recording, operation::stop_preview,
            operation::release_recording, operation::release_preview, operation::test_orientation_release};
}
std::vector<operation> case_steps(test_case selected)
{
    switch (selected) {
    case test_case::monkey: return {};
    case test_case::rotation_cycle:
        return {operation::test_portrait, operation::prepare_preview, operation::start_preview,
            operation::prepare_recording, operation::test_landscape, operation::test_portrait,
            operation::stop_preview, operation::release_recording, operation::release_preview,
            operation::test_orientation_release};
    case test_case::preview_cycle:
        return {operation::prepare_preview, operation::start_preview,
                operation::stop_preview, operation::release_preview};
    case test_case::recording_cycle:
        return {operation::prepare_recording, operation::start_recording,
                operation::stop_recording, operation::release_recording};
    case test_case::combined_cycle:
        // 保留录像预热，释放后重新准备预览；覆盖两分支的共享与准备优先规则。
        return {operation::prepare_preview, operation::start_preview,
                operation::prepare_recording, operation::start_recording,
                operation::stop_recording, operation::release_preview,
                operation::prepare_preview, operation::start_preview,
                operation::stop_preview, operation::release_preview, operation::release_recording};
    }
    return {};
}
bool released(const camera_control_snapshot& value)
{
    const auto& c = value.camera;
    return value.state_query_status == 0 && !c.preview_resources_present && !c.recording_resources_present &&
        !c.preview_prepared && !c.recording_prepared && !c.preview_runtime_active && !c.recording_runtime_active &&
        !c.preview_running && !c.recording_running && !c.source_restore_pending &&
        !c.preview_preparation_restore_pending && c.reconfiguration_status == 0 && !c.test_rotation;
}
std::uint64_t elapsed(test_runner::clock::time_point from, test_runner::clock::time_point to)
{
    return to > from ? static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(to - from).count()) : 0;
}
}

test_runner::test_runner(camera_control_session& control, const test_recording_files& files,
                         const test_action_catalog& actions)
    : m_control(control), m_files(files), m_actions(actions), m_owner(std::this_thread::get_id()) {}

test_submission test_runner::start_test(const test_config& config)
{
    if ((config.selected != test_case::monkey && (!config.rounds || config.rounds > 10000)) ||
        config.interval_ms < 100 || config.interval_ms > 60000 ||
        config.active_ms < 1000 || config.active_ms > 5000) { return {test_submission_status::invalid, 0}; }
    auto script = case_steps(config.selected);
    if ((config.selected != test_case::monkey && script.empty()) ||
        (config.selected == test_case::monkey && (!config.operations || config.operations > 10000))) {
        return {test_submission_status::invalid, 0};
    }
    // 目录扩展必须显式提供完整契约，重复操作或缺少清理动作时拒绝任务。
    for (std::size_t i = 0; i < m_actions.size(); ++i) {
        const auto& action = m_actions[i];
        if (!action.name || !action.eligible || !action.command || !action.verify) { return {test_submission_status::invalid, 0}; }
        const std::string name(action.name);
        if (name.empty() || name.size() > 64 || name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") != std::string::npos) {
            return {test_submission_status::invalid, 0};
        }
        for (std::size_t j = 0; j < i; ++j) {
            if (m_actions[j].operation == action.operation) { return {test_submission_status::invalid, 0}; }
        }
    }
    for (const auto operation : cleanup_steps()) {
        if (!find_test_action(m_actions, operation)) { return {test_submission_status::invalid, 0}; }
    }
    auto preparation = cleanup_steps();
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_job.active) { return {test_submission_status::busy, m_job.id}; }
    if (!m_next_id) { return {test_submission_status::unavailable, 0}; }
    if (config.selected == test_case::rotation_cycle && !m_control.query_status().camera.orientation_test_supported) {
        return {test_submission_status::unavailable, 0};
    }
    const auto token = m_control.acquire_session();
    if (!token) { return {test_submission_status::unavailable, 0}; }
    try {
        // 释放控制权后可能出现同名新录像，绝不跨会话按旧路径自动删除。
        // 上次删除失败须用户先检查并清理；确认该路径已不存在后才能继续测试。
        if (!m_recording_path.empty() && !m_files.absent(m_recording_path)) {
            m_control.release_session(*token);
            return {test_submission_status::unavailable, 0};
        }
        m_recording_path.clear();
        m_token = *token;
        m_job = {};
        m_job.id = m_next_id;
        m_next_id = m_next_id == std::numeric_limits<std::uint64_t>::max() ? 0 : m_next_id + 1;
        m_job.config = config;
        m_selector = monkey_selector(config.seed);
        m_job.algorithm_version = config.selected == test_case::monkey ? kMonkeyAlgorithmVersion : 0;
        m_recording_deadline.reset();
        m_forced = false;
        m_job.active = true;
        m_job.state = test_state::preparing;
        m_started = clock::now();
        m_ready = m_started;
        m_pending = 0;
        m_step_number = 0;
        m_cleanup_error = hal::CONTROL_OK;
        m_index = 0;
        m_preparing = true;
        m_cleaning = false;
        m_script = std::move(preparation);
        SV_LOG_INFO("testing", "Test %llu begin case=%s rounds=%u interval_ms=%u active_ms=%u operations=%u seed=%u algorithm=%u",
            static_cast<unsigned long long>(m_job.id), test_case_name(config.selected), config.rounds,
            config.interval_ms, config.active_ms, config.operations, config.seed, m_job.algorithm_version);
        return {test_submission_status::accepted, m_job.id};
    } catch (...) {
        m_control.release_session(*token);
        m_token = 0;
        m_job.active = false;
        return {test_submission_status::unavailable, 0};
    }
}

bool test_runner::stop_test(std::uint64_t id)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!id || id != m_job.id || !m_job.active) { return false; }
    m_job.stop_requested = true;
    return true;
}

test_snapshot test_runner::test_status() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    auto value = m_job;
    if (value.active) { value.elapsed_ms = elapsed(m_started, clock::now()); }
    return value;
}

void test_runner::fail(const char* reason, int status)
{
    if (m_job.failure.empty()) {
        m_job.failure = reason;
        m_job.failure_status = status;
    }
    return;
}
void test_runner::begin_cleanup()
{
    m_script = cleanup_steps();
    m_index = 0;
    m_preparing = false;
    m_cleaning = true;
    m_job.state = test_state::cleaning;
    return;
}
bool test_runner::erase_recording(const camera_control_snapshot& value)
{
    if (m_recording_path.empty()) { return true; }
    if (value.state_query_status != 0 || value.camera.recording_running || value.camera.recording_runtime_active) { return false; }
    if (!m_files.erase(m_recording_path)) { return false; }
    m_recording_path.clear();
    return true;
}

bool test_runner::verify_step(operation value, const camera_control_snapshot& snapshot) const
{
    if (snapshot.state_query_status != 0) { return false; }
    const auto* action = find_test_action(m_actions, value);
    return action && action->verify(m_before.camera, snapshot.camera);
}
void test_runner::record_step(int status, clock::time_point now)
{
    const auto* action = find_test_action(m_actions, m_operation);
    test_step_result entry{++m_step_number,
        m_preparing || m_cleaning || m_job.config.selected == test_case::monkey ? 0u : m_job.completed_rounds + 1,
        action ? action->name : "unknown", status, elapsed(m_submitted, now)};
    if (m_job.config.selected == test_case::monkey) {
        entry.action_number = m_preparing || m_cleaning ? 0 : m_job.completed_operations + 1;
        entry.random_state = m_selector.state();
        entry.forced = m_forced;
        entry.before_state = describe_test_state(m_before);
        entry.after_state = describe_test_state(m_control.query_status());
    }
    if (m_job.recent_steps.size() == kRecentStepCapacity) { m_job.recent_steps.pop_front(); }
    m_job.recent_steps.push_back(entry);
    if (m_job.config.selected == test_case::monkey) {
        SV_LOG_INFO("testing", "Test %llu step=%llu round=%u action=%u op=%s status=%d elapsed_ms=%llu seed=%u algorithm=%u rng=%u forced=%d before={%s} after={%s}",
            static_cast<unsigned long long>(m_job.id), static_cast<unsigned long long>(entry.number), entry.round,
            entry.action_number, entry.operation.c_str(), status, static_cast<unsigned long long>(entry.elapsed_ms),
            m_job.config.seed, m_job.algorithm_version, entry.random_state, entry.forced,
            entry.before_state.c_str(), entry.after_state.c_str());
    } else {
        SV_LOG_INFO("testing", "Test %llu step=%llu round=%u op=%s status=%d elapsed_ms=%llu",
            static_cast<unsigned long long>(m_job.id), static_cast<unsigned long long>(entry.number), entry.round,
            entry.operation.c_str(), status, static_cast<unsigned long long>(entry.elapsed_ms));
    }
    return;
}

void test_runner::finish(clock::time_point now)
{
    const auto snapshot = m_control.query_status();
    const bool files_removed = erase_recording(snapshot);
    const bool resources_released = released(snapshot);
    m_job.cleanup_status = files_removed && resources_released ? m_cleanup_error : hal::CONTROL_INVALID_STATE;
    if (!files_removed) {
        SV_LOG_ERROR("testing", "Test %llu recording cleanup unresolved, check manually: %s",
            static_cast<unsigned long long>(m_job.id), m_recording_path.c_str());
    }
    if (m_job.cleanup_status != 0) {
        fail(!files_removed ? "recording_cleanup_failed" : !resources_released ? "resource_cleanup_failed" :
             "cleanup_step_failed", m_job.cleanup_status);
    }
    if (!m_control.release_session(m_token)) { fail("control_release_failed", hal::CONTROL_INVALID_STATE); return; }
    m_token = 0;
    m_job.active = false;
    m_job.elapsed_ms = elapsed(m_started, now);
    m_job.current_step.clear();
    m_job.state = !m_job.failure.empty() ? test_state::failed : m_job.stop_requested ? test_state::stopped : test_state::passed;
    SV_LOG_INFO("testing", "Test %llu end state=%s completed=%u operations=%u elapsed_ms=%llu cleanup=%d failure=%s",
        static_cast<unsigned long long>(m_job.id), test_state_name(m_job.state), m_job.completed_rounds,
        m_job.completed_operations, static_cast<unsigned long long>(m_job.elapsed_ms), m_job.cleanup_status, m_job.failure.c_str());
    return;
}

bool test_runner::choose_monkey_action(clock::time_point now)
{
    if (m_job.completed_operations >= m_job.config.operations) { begin_cleanup(); return true; }
    const auto state = m_control.query_status();
    if (!healthy_test_state(state)) {
        fail("monkey_state_unavailable", hal::CONTROL_INVALID_STATE); begin_cleanup(); return false;
    }
    const test_action* action = nullptr;
    m_forced = m_recording_deadline && now >= *m_recording_deadline;
    if (m_forced) { action = find_test_action(m_actions, operation::stop_recording); }
    else { action = m_selector.next(m_actions, state); }
    if (!action || !action->eligible(state.camera)) {
        fail("monkey_no_action", hal::CONTROL_INVALID_STATE); begin_cleanup(); return false;
    }
    m_script.assign(1, action->operation);
    m_index = 0;
    return true;
}

void test_runner::tick(clock::time_point now)
{
    if (std::this_thread::get_id() != m_owner) { return; }
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_job.active) { return; }
    if (m_pending) {
        const auto result = m_control.query(m_pending);
        if (now - m_submitted >= kStepTimeout) { fail("step_timeout", hal::CONTROL_WOULD_BLOCK); }
        if (result && (result->state == request_state::queued || result->state == request_state::executing)) { return; }
        const auto snapshot = m_control.query_status();
        if (!result && (snapshot.active_request || snapshot.pending_requests)) { return; }
        int status = result && result->state == request_state::completed && result->camera_status
            ? *result->camera_status : hal::CONTROL_INVALID_STATE;
        if (m_operation == operation::start_recording && snapshot.camera.recording_file_created &&
            snapshot.camera.recording_sequence != m_previous_recording_sequence) {
            // 包括开录部分失败后留下的文件；旧用户录像路径从不纳入本任务。
            m_recording_path = snapshot.camera.recording_path;
        }
        if (status == 0 && m_operation == operation::start_recording && m_recording_path.empty()) { status = hal::CONTROL_INVALID_STATE; }
        if (status == 0 && !verify_step(m_operation, snapshot)) { status = hal::CONTROL_INVALID_STATE; }
        if (m_operation == operation::stop_recording && !erase_recording(snapshot)) {
            status = hal::CONTROL_INVALID_STATE;
        }
        if (!m_preparing && !m_cleaning && m_job.config.selected == test_case::monkey) {
            const auto& c = snapshot.camera;
            if (!healthy_test_state(snapshot)) {
                if (status == 0) { status = hal::CONTROL_INVALID_STATE; }
            }
            if (m_operation == operation::start_recording && status == 0) {
                // 从提交时刻计时，慢启动不会额外延长测试录像。
                m_recording_deadline = m_submitted + std::chrono::milliseconds(m_job.config.active_ms);
            }
            if (!c.recording_running && !c.recording_runtime_active) { m_recording_deadline.reset(); }
        }
        record_step(status, now);
        if (status == 0 && !m_preparing && !m_cleaning && m_job.config.selected == test_case::monkey) {
            ++m_job.completed_operations;
        }
        m_pending = 0;
        ++m_index;
        if (status != 0) {
            if (m_cleaning && m_cleanup_error == 0) { m_cleanup_error = status; }
            else if (!m_cleaning) { fail("step_failed", status); }
        }
        const bool hold = m_job.config.selected != test_case::monkey && !m_preparing && !m_cleaning &&
            (m_operation == operation::start_preview || m_operation == operation::start_recording);
        m_ready = m_preparing || m_cleaning ? now :
            now + std::chrono::milliseconds(hold ? m_job.config.active_ms : m_job.config.interval_ms);
    }
    if (!m_cleaning && (m_job.stop_requested || !m_job.failure.empty())) { begin_cleanup(); m_ready = now; }
    if (!m_recording_path.empty() && !m_files.within_limit(m_recording_path) && !m_cleaning) {
        fail("recording_size_limit", hal::CONTROL_INVALID_STATE);
        begin_cleanup(); m_ready = now;
    }
    if (!m_cleaning && m_recording_deadline && m_ready > *m_recording_deadline) { m_ready = *m_recording_deadline; }
    if (now < m_ready) { return; }
    if (m_index == m_script.size()) {
        if (m_cleaning) { finish(now); return; }
        if (m_preparing) {
            if (!released(m_control.query_status())) { fail("initial_cleanup_failed", hal::CONTROL_INVALID_STATE); begin_cleanup(); }
            else {
                m_preparing = false;
                m_job.state = test_state::running;
                if (m_job.config.selected == test_case::monkey) {
                    if (!choose_monkey_action(now)) { return; }
                } else { m_script = case_steps(m_job.config.selected); }
                m_index = 0;
            }
        } else if (m_job.config.selected == test_case::monkey) {
            if (!choose_monkey_action(now)) { return; }
        } else {
            if (!released(m_control.query_status()) || !erase_recording(m_control.query_status())) {
                fail("round_cleanup_failed", hal::CONTROL_INVALID_STATE); begin_cleanup();
            } else {
                ++m_job.completed_rounds;
                if (m_job.completed_rounds == m_job.config.rounds) { begin_cleanup(); }
                else { m_index = 0; }
            }
        }
    }
    m_operation = m_script[m_index];
    if (m_operation == operation::start_recording && !m_files.has_space()) {
        fail("insufficient_recording_space", hal::CONTROL_INVALID_STATE); begin_cleanup(); return;
    }
    const auto* action = find_test_action(m_actions, m_operation);
    if (!action) { fail("monkey_no_action", hal::CONTROL_INVALID_STATE); begin_cleanup(); return; }
    const auto command = action->command(m_job.config);
    if (command.operation != m_operation) { fail("command_rejected", hal::CONTROL_INVALID_STATE); begin_cleanup(); return; }
    m_before = m_control.query_status();
    // 清理阶段不算随机动作，也不继承上一条强制停止标记。
    if (m_preparing || m_cleaning) { m_forced = false; }
    m_previous_recording_sequence = m_control.query_status().camera.recording_sequence;
    const auto submitted = m_control.submit_session(m_token, command);
    if (submitted.status != submission_status::accepted) {
        fail("command_rejected", hal::CONTROL_INVALID_STATE);
        if (m_cleaning) { if (m_cleanup_error == 0) { m_cleanup_error = hal::CONTROL_INVALID_STATE; } ++m_index; }
        else { begin_cleanup(); }
        return;
    }
    m_pending = submitted.id;
    m_submitted = now;
    m_job.current_step = action->name;
    if (m_job.config.selected == test_case::monkey) {
        const auto before = describe_test_state(m_before);
        SV_LOG_INFO("testing", "Test %llu step=%llu event=begin action=%u op=%s seed=%u algorithm=%u rng=%u forced=%d before={%s}",
            static_cast<unsigned long long>(m_job.id), static_cast<unsigned long long>(m_step_number + 1),
            m_preparing || m_cleaning ? 0u : m_job.completed_operations + 1,
            action->name, m_job.config.seed, m_job.algorithm_version, m_selector.state(), m_forced, before.c_str());
    }

    return;
}
}

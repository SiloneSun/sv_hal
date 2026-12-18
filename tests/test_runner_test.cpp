#include "app/testing/test_runner.h"
#include "app/web/test_form.h"
#include <cstdlib>
#include <map>
#include <algorithm>
#include <thread>

namespace {
using namespace sx_app;
void check(bool value) { if (!value) { std::abort(); } return; }
class files final : public test_recording_files {
public:
    bool space{true};
    bool size_ok{true};
    bool erase_ok{true};
    bool absent_ok{false};
    bool absent(const std::string&) const override { return absent_ok; }
    mutable unsigned erased{0};
    bool has_space() const override { return space; }
    bool within_limit(const std::string&) const override { return size_ok; }
    bool erase(const std::string& path) const override {
        check(path == "/tmp/record_task.h264");
        ++erased; return erase_ok;
    }
};
// 模拟控制边界：真正执行的延后到complete，验证tick不直接碰硬件。
class endpoint final : public camera_control_session {
public:
    camera_control_snapshot value;
    bool owned{false};
    bool reject_acquire{false};
    bool bad_state{false};
    bool fail_cleanup{false};
    bool fail_stop_once{false};
    bool fail_start_after_file{false};
    bool fail_start_without_file{false};
    bool fail_automatic_on_query{false};
    std::optional<camera_operation> fail_operation;
    std::optional<camera_result> result;
    unsigned submissions{0};
    std::vector<camera_operation> submitted_operations;
    std::optional<std::uint64_t> acquire_session() override {
        if (owned || reject_acquire || value.camera.recording_running || value.camera.recording_runtime_active) { return std::nullopt; }
        owned = true; value.exclusively_owned = true; return 7;
    }
    bool release_session(std::uint64_t token) override {
        check(token == 7);
        if (value.pending_requests) { return false; }
        owned = false; value.exclusively_owned = false; return true;
    }
    submission submit(const camera_command&) override { return {submission_status::exclusively_owned, 0}; }
    submission submit_session(std::uint64_t token, const camera_command& command) override {
        check(owned && token == 7 && !value.pending_requests);
        if (command.operation == camera_operation::prepare_recording) {
            check(command.recording.bitrate_selection == recording_bitrate_selection::explicit_bitrate &&
                  command.recording.encoder.bitrate_bps == 2000000);
        }
        ++submissions;
        submitted_operations.push_back(command.operation);
        result = camera_result{submissions, command.operation, request_state::queued, std::nullopt};
        value.pending_requests = 1;
        return {submission_status::accepted, submissions};
    }
    std::optional<camera_result> query(std::uint64_t id) const override {
        check(result && id == result->id); return result;
    }
    camera_control_snapshot query_status() const override { return value; }
    void complete() {
        if (!value.pending_requests) { return; }
        value.pending_requests = 0;
        result->state = request_state::completed;
        result->camera_status = 0;
        const auto op = result->operation;
        if (fail_operation == op) { result->camera_status = hal::CONTROL_UNSUPPORTED; return; }
        auto& c = value.camera;
        switch (op) {
        case camera_operation::prepare_preview:
            if (!bad_state) { c.preview_prepared = c.preview_resources_present = true; } break;
        case camera_operation::start_preview: c.preview_running = c.preview_runtime_active = true; break;
        case camera_operation::stop_preview: c.preview_running = c.preview_runtime_active = false; break;
        case camera_operation::release_preview:
            if (fail_cleanup) { result->camera_status = -4; break; }
            c.preview_running = c.preview_runtime_active = c.preview_prepared = c.preview_resources_present = false;
            c.automatic_reconfiguration_status = 0; break;
        case camera_operation::prepare_recording:
            c.recording_prepared = c.recording_resources_present = true;
            c.recording = recording_config{}; c.recording->encoder.bitrate_bps = 2000000;
            break;
        case camera_operation::start_recording:
            c.recording_file_created = !fail_start_without_file;
            c.recording_path = "/tmp/record_task.h264"; ++c.recording_sequence;
            if (fail_start_after_file || fail_start_without_file) { result->camera_status = -4; break; }
            c.recording_running = c.recording_runtime_active = true; break;
        case camera_operation::stop_recording:
            if (fail_stop_once && c.recording_runtime_active) { fail_stop_once = false; result->camera_status = -4; break; }
            c.recording_running = c.recording_runtime_active = false; break;
        case camera_operation::release_recording:
            c.recording_running = c.recording_runtime_active = c.recording_prepared = c.recording_resources_present = false;
            c.recording.reset(); break;
        case camera_operation::test_portrait:
        case camera_operation::test_landscape: {
            const bool landscape = op == camera_operation::test_landscape;
            c.test_rotation = landscape ? hal::display_rotation::ROTATION_90 : hal::display_rotation::ROTATION_0;
            if (c.preview_prepared) {
                c.sensor = landscape ? hal::sensor_mode{3840,2160,30,1} : hal::sensor_mode{1728,3072,30,1};
                c.preview_output = landscape ? hal::scl_output_config{true,{},302,170} : hal::scl_output_config{true,{},170,302};
                c.sensor_query_status = c.preview_query_status = 0;
                if (c.recording_prepared) {
                    if (!c.recording) { c.recording = recording_config{}; }
                    c.recording->encoder.width = landscape ? 3840 : 1080;
                    c.recording->encoder.height = landscape ? 2160 : 1920;
                }
            }
            break;
        }
        case camera_operation::test_orientation_release:
            if (c.preview_resources_present || c.recording_resources_present || c.preview_runtime_active || c.recording_runtime_active) {
                result->camera_status = hal::CONTROL_WOULD_BLOCK; break;
            }
            c.test_rotation.reset(); break;
        case camera_operation::query_recording_capabilities:
            if (fail_automatic_on_query) { c.automatic_reconfiguration_status = hal::CONTROL_INVALID_STATE; }
            break;
        default: std::abort();
        }
        return;
    }
};
void drive(test_runner& runner, endpoint& control, test_runner::clock::time_point& now)
{
    for (unsigned i = 0; runner.test_status().active && i < 12000; ++i) {
        runner.tick(now); control.complete(); now += std::chrono::milliseconds(100);
    }
    check(!runner.test_status().active);
    return;
}
}
int main()
{
    using namespace sx_app;
    for (const auto selected : {test_case::preview_cycle, test_case::recording_cycle, test_case::combined_cycle}) {
        endpoint control; files artifacts; test_runner runner(control, artifacts);
        control.value.camera.preview_prepared = control.value.camera.preview_running = true;
        control.value.camera.preview_resources_present = control.value.camera.preview_runtime_active = true;
        const auto submitted = runner.start_test({selected, 3, 100, 1000});
        check(submitted.status == test_submission_status::accepted && control.owned && !control.submissions);
        check(runner.start_test({}).status == test_submission_status::busy);
        auto now = test_runner::clock::now(); drive(runner, control, now);
        const auto result = runner.test_status();
        check(result.state == test_state::passed && result.completed_rounds == 3 && !control.owned && !result.cleanup_status);
        check(!control.value.camera.preview_resources_present && !control.value.camera.recording_resources_present);
        check(artifacts.erased == (selected == test_case::preview_cycle ? 0u : 3u));
    }
    {
        endpoint control; files artifacts; test_runner runner(control, artifacts);
        check(runner.start_test({test_case::preview_cycle, 0, 100, 1000}).status == test_submission_status::invalid);
        control.value.camera.recording_running = true;
        check(runner.start_test({}).status == test_submission_status::unavailable && !control.submissions);
        control.value.camera.recording_running = false;
        check(runner.start_test({}).status == test_submission_status::accepted);
        auto now = test_runner::clock::now(); runner.tick(now);
        const auto submitted = control.submissions;
        std::thread foreign([&] { runner.tick(now); }); foreign.join();
        check(control.submissions == submitted);
        check(!runner.stop_test(runner.test_status().id + 1));
        check(runner.stop_test(runner.test_status().id));
        runner.tick(now); check(control.submissions == submitted); // 等待已排队步骤完成。
        control.complete(); drive(runner, control, now);
        check(runner.test_status().state == test_state::stopped && !control.owned);
    }
    {
        endpoint control; files artifacts; test_runner runner(control, artifacts);
        control.fail_stop_once = true;
        check(runner.start_test({test_case::recording_cycle, 1, 100, 1000}).status == test_submission_status::accepted);
        auto now = test_runner::clock::now();
        for (unsigned i = 0; !control.value.camera.recording_running && i < 100; ++i) {
            runner.tick(now); control.complete(); now += std::chrono::milliseconds(100);
        }
        check(control.value.camera.recording_running && runner.stop_test(runner.test_status().id));
        drive(runner, control, now);
        check(runner.test_status().state == test_state::failed && runner.test_status().cleanup_status == -4 &&
              runner.test_status().failure == "cleanup_step_failed" && artifacts.erased == 1 &&
              !control.value.camera.recording_resources_present);
    }
    {
        endpoint control; files artifacts; test_runner runner(control, artifacts);
        control.bad_state = true;
        check(runner.start_test({test_case::preview_cycle, 1, 100, 1000}).status == test_submission_status::accepted);
        auto now = test_runner::clock::now(); drive(runner, control, now);
        check(runner.test_status().state == test_state::failed && runner.test_status().failure == "step_failed");
    }
    {
        endpoint control; files artifacts; test_runner runner(control, artifacts);
        control.fail_start_after_file = true;
        check(runner.start_test({test_case::recording_cycle, 2, 100, 1000}).status == test_submission_status::accepted);
        auto now = test_runner::clock::now(); drive(runner, control, now);
        check(runner.test_status().state == test_state::failed && artifacts.erased == 1 && !control.owned);
    }
    {
        endpoint control; files artifacts; test_runner runner(control, artifacts);
        control.fail_start_without_file = true;
        check(runner.start_test({test_case::recording_cycle, 1, 100, 1000}).status == test_submission_status::accepted);
        auto now = test_runner::clock::now(); drive(runner, control, now);
        check(runner.test_status().state == test_state::failed && artifacts.erased == 0);
    }
    {
        endpoint control; files artifacts; test_runner runner(control, artifacts);
        artifacts.size_ok = false;
        check(runner.start_test({test_case::recording_cycle, 1, 100, 1000}).status == test_submission_status::accepted);
        auto now = test_runner::clock::now(); drive(runner, control, now);
        check(runner.test_status().failure == "recording_size_limit" && artifacts.erased == 1);
    }
    {
        endpoint control; files artifacts; test_runner runner(control, artifacts);
        artifacts.erase_ok = false;
        check(runner.start_test({test_case::recording_cycle, 2, 100, 1000}).status == test_submission_status::accepted);
        auto now = test_runner::clock::now(); drive(runner, control, now);
        check(runner.test_status().state == test_state::failed && runner.test_status().cleanup_status != 0 &&
              runner.test_status().completed_rounds == 0);
        check(runner.start_test({}).status == test_submission_status::unavailable);
        artifacts.erase_ok = true;
        check(runner.start_test({}).status == test_submission_status::unavailable); // 不自动重删旧路径。
        artifacts.absent_ok = true; // 模拟用户检查并删除遗留文件。
        check(runner.start_test({test_case::preview_cycle, 1, 100, 1000}).status == test_submission_status::accepted);
        drive(runner, control, now);
        check(runner.test_status().state == test_state::passed);
    }
    {
        endpoint control; files artifacts; test_runner runner(control, artifacts);
        artifacts.space = false;
        check(runner.start_test({test_case::recording_cycle, 1, 100, 1000}).status == test_submission_status::accepted);
        auto now = test_runner::clock::now(); drive(runner, control, now);
        check(runner.test_status().failure == "insufficient_recording_space" && !artifacts.erased);
    }
    {
        endpoint control; files artifacts; test_runner runner(control, artifacts);
        check(runner.start_test({}).status == test_submission_status::accepted);
        auto now = test_runner::clock::now(); runner.tick(now);
        now += std::chrono::seconds(31); runner.tick(now);
        check(runner.test_status().active && control.submissions == 1); // 超时不越过在途操作。
        control.complete(); drive(runner, control, now);
        check(runner.test_status().state == test_state::failed && runner.test_status().failure == "step_timeout");
    }
    {
        endpoint control; files artifacts; test_runner runner(control, artifacts);
        check(runner.start_test({test_case::preview_cycle, 30, 100, 1000}).status == test_submission_status::accepted);
        auto now = test_runner::clock::now(); drive(runner, control, now);
        check(runner.test_status().recent_steps.size() == 64);
    }
    {
        endpoint control; files artifacts; test_runner runner(control, artifacts);
        test_config config; config.selected = test_case::rotation_cycle; config.rounds = 2;
        check(runner.start_test(config).status == test_submission_status::unavailable && !control.owned);
        control.value.camera.orientation_test_supported = true;
        check(runner.start_test(config).status == test_submission_status::accepted);
        auto now = test_runner::clock::now(); drive(runner, control, now);
        check(runner.test_status().state == test_state::passed && runner.test_status().completed_rounds == 2 &&
              !control.value.camera.test_rotation && !control.owned);
    }
    {
        endpoint control; files artifacts; test_runner runner(control, artifacts);
        control.value.camera.orientation_test_supported = true;
        test_config config; config.selected = test_case::rotation_cycle; config.rounds = 2;
        check(runner.start_test(config).status == test_submission_status::accepted);
        auto now = test_runner::clock::now();
        for (unsigned i = 0; !control.value.camera.test_rotation && i < 100; ++i) {
            runner.tick(now); control.complete(); now += std::chrono::milliseconds(100);
        }
        check(control.value.camera.test_rotation && runner.stop_test(runner.test_status().id));
        drive(runner, control, now);
        check(runner.test_status().state == test_state::stopped && !control.value.camera.test_rotation);
    }
    {
        endpoint control; files artifacts; test_runner runner(control, artifacts);
        control.value.camera.orientation_test_supported = true;
        test_config config; config.selected = test_case::rotation_cycle;
        check(runner.start_test(config).status == test_submission_status::accepted);
        auto now = test_runner::clock::now();
        for (unsigned i = 0; !control.value.camera.preview_prepared && i < 100; ++i) {
            runner.tick(now); control.complete(); now += std::chrono::milliseconds(100);
        }
        check(control.value.camera.preview_prepared && control.value.camera.test_rotation);
        control.fail_cleanup = true;
        check(runner.stop_test(runner.test_status().id)); drive(runner, control, now);
        check(runner.test_status().state == test_state::failed && runner.test_status().cleanup_status != 0 &&
              control.value.camera.test_rotation && !control.owned);
        control.fail_cleanup = false;
        check(runner.start_test(config).status == test_submission_status::accepted);
        check(runner.stop_test(runner.test_status().id)); drive(runner, control, now);
        check(!control.value.camera.test_rotation && !control.value.camera.preview_resources_present);
    }
    {
        camera_control_snapshot state; state.camera.orientation_test_supported = true;
        const auto* portrait = find_test_action(camera_test_actions(), camera_operation::test_portrait);
        const auto* landscape = find_test_action(camera_test_actions(), camera_operation::test_landscape);
        check(portrait->eligible(state.camera) && landscape->eligible(state.camera));
        state.camera.test_rotation = hal::display_rotation::ROTATION_0;
        check(!portrait->eligible(state.camera) && landscape->eligible(state.camera));
        camera_status before = state.camera, after = before;
        before.preview_prepared = before.preview_resources_present = true;
        before.recording_prepared = before.recording_resources_present = true;
        before.recording = recording_config{};
        after = before;
        after.test_rotation = hal::display_rotation::ROTATION_90;
        after.sensor = hal::sensor_mode{3840,2160,30,1};
        after.preview_output = hal::scl_output_config{true,{},302,170};
        after.sensor_query_status = after.preview_query_status = 0;
        check(landscape->verify(before, after));
        after.recording->encoder.gop_frames += 1;
        check(!landscape->verify(before, after));
        after.recording = before.recording; after.recording->encoder.bitrate_bps += 1;
        check(!landscape->verify(before, after));
        before.preview_prepared = before.preview_resources_present = false;
        after = before; after.test_rotation = hal::display_rotation::ROTATION_90;
        check(landscape->verify(before, after)); // 仅切换来源不触碰录像预热。
        after.recording->encoder.gop_frames += 1;
        check(!landscape->verify(before, after));
        after.recording = before.recording; after.recording->encoder.width /= 2;
        check(!landscape->verify(before, after));

        state.camera.recording_running = true;
        check(!portrait->eligible(state.camera) && !landscape->eligible(state.camera));
    }
    // 动作目录扩展独立于随机调度：注册一个新命令即可参与选择和状态校验。
    {
        test_action_catalog actions = camera_test_actions();
        for (auto& action : actions) { action.eligible = [](const camera_status&) { return false; }; }
        actions.push_back({camera_operation::query_recording_capabilities, "query_recording_capabilities",
            [](const camera_status&) { return true; },
            [](const test_config&) { return camera_command{camera_operation::query_recording_capabilities, {}}; },
            [](const camera_status& before, const camera_status& after) {
                return before.preview_prepared == after.preview_prepared && before.recording_prepared == after.recording_prepared;
            }});
        endpoint control; files artifacts; test_runner runner(control, artifacts, actions);
        test_config config; config.selected = test_case::monkey; config.operations = 7; config.seed = 0;
        check(runner.start_test(config).status == test_submission_status::accepted);
        auto now = test_runner::clock::now(); drive(runner, control, now);
        const auto result = runner.test_status();
        check(result.state == test_state::passed && result.completed_operations == 7 && result.completed_rounds == 0);
        check(std::count(control.submitted_operations.begin(), control.submitted_operations.end(),
                         camera_operation::query_recording_capabilities) == 7);
        check(result.algorithm_version == kMonkeyAlgorithmVersion);
        control.fail_automatic_on_query = true;
        config.operations = 1;
        check(runner.start_test(config).status == test_submission_status::accepted);
        drive(runner, control, now);
        check(runner.test_status().state == test_state::failed && runner.test_status().completed_operations == 0 &&
              runner.test_status().failure == "step_failed" && control.value.camera.automatic_reconfiguration_status == 0);

        for (const auto& step : result.recent_steps) {
            check(!step.before_state.empty() && !step.after_state.empty());
        }
    }
    // 普通启停/释放不能偷偷改变另一功能的配置；准备阶段允许已确认的源协调。
    {
        camera_status before, after;
        before.recording_prepared = before.recording_resources_present = true;
        before.recording = recording_config{};
        after = before; after.recording->encoder.bitrate_bps += 1;
        const auto* stop_preview = find_test_action(camera_test_actions(), camera_operation::stop_preview);
        check(stop_preview && !stop_preview->verify(before, after));
        after.preview_prepared = after.preview_resources_present = true;
        const auto* prepare_preview = find_test_action(camera_test_actions(), camera_operation::prepare_preview);
        check(prepare_preview && prepare_preview->verify(before, after));
    }
    {
        endpoint control; files artifacts;
        auto actions = camera_test_actions();
        actions[0].name = "bad\"name";
        test_runner runner(control, artifacts, actions);
        check(runner.start_test({}).status == test_submission_status::invalid && !control.owned);
    }
    // 种子58日志：无预览切为竖向、横向录像开录后，不能再抽需要切源的准备预览。
    {
        camera_status state;
        state.recording_prepared = state.recording_resources_present = true;
        state.recording_running = state.recording_runtime_active = true;
        state.sensor_query_status = hal::CONTROL_OK;
        state.sensor = hal::sensor_mode{3840,2160,30,1};
        state.test_rotation = hal::display_rotation::ROTATION_0;
        const auto* prepare = find_test_action(camera_test_actions(), camera_operation::prepare_preview);
        check(!prepare->eligible(state));
        state.test_rotation = hal::display_rotation::ROTATION_90;
        check(prepare->eligible(state)); // 同比例仍覆盖录像中动态新增预览。
        state.sensor = hal::sensor_mode{1728,3072,30,1};
        check(!prepare->eligible(state));
        state.test_rotation = hal::display_rotation::ROTATION_0;
        check(prepare->eligible(state));
        state.sensor.reset(); check(!prepare->eligible(state));
        state.sensor = hal::sensor_mode{3840,2160,30,1}; state.sensor_query_status = -4;
        check(!prepare->eligible(state));
        state.sensor_query_status = 0; state.recording_running = false;
        check(!prepare->eligible(state)); // 残留运行申请也保护。
        state.recording_runtime_active = false;
        check(prepare->eligible(state)); // 未运行预热允许预览优先切源。
        state.recording_running = state.recording_runtime_active = true; state.test_rotation.reset();
        check(prepare->eligible(state)); // 无模拟方向沿用原硬件能力边界。
    }
    // 固定目录/状态与种子下选择一致，候选不读被独占禁用的网页按钮提示。
    {
        camera_control_snapshot state; state.exclusively_owned = true;
        monkey_selector a(1), b(1);
        const auto* first = a.next(camera_test_actions(), state);
        check(first && first->operation == camera_operation::prepare_preview);
        check(a.state() == 1015568748u);
        check(b.next(camera_test_actions(), state)->operation == first->operation);
        state.camera.preview_prepared = state.camera.preview_resources_present = true;
        for (unsigned i = 0; i < 100; ++i) {
            const auto* left = a.next(camera_test_actions(), state);
            const auto* right = b.next(camera_test_actions(), state);
            check(left && right && left->operation == right->operation && left->eligible(state.camera));
            check(left->operation != camera_operation::prepare_preview && left->operation != camera_operation::stop_preview);
        }
        const auto prior = a.state();
        state.state_query_status = -4;
        check(!a.next(camera_test_actions(), state) && a.state() == prior);
    }
    {
        std::vector<camera_operation> sequence;
        for (unsigned repeat = 0; repeat < 2; ++repeat) {
            endpoint control; files artifacts; test_runner runner(control, artifacts);
            test_config config; config.selected = test_case::monkey; config.seed = 12345; config.operations = 300; config.interval_ms = 100;
            check(runner.start_test(config).status == test_submission_status::accepted);
            auto now = test_runner::clock::now(); drive(runner, control, now);
            const auto result = runner.test_status();
            check(result.state == test_state::passed && result.completed_operations == 300 && result.recent_steps.size() == 64);
            check(!control.value.camera.recording_resources_present && !control.value.camera.preview_resources_present);
            if (!repeat) { sequence = control.submitted_operations; }
            else { check(sequence == control.submitted_operations); }
        }
    }
    // 大间隔不会推迟到时停止；强制停止被记录且计入操作数，不消耗随机数。
    {
        endpoint control; files artifacts;
        test_action_catalog actions = camera_test_actions();
        for (auto& action : actions) {
            if (action.operation == camera_operation::prepare_preview || action.operation == camera_operation::start_preview ||
                action.operation == camera_operation::stop_preview || action.operation == camera_operation::release_preview ||
                action.operation == camera_operation::stop_recording || action.operation == camera_operation::release_recording) {
                action.eligible = [](const camera_status&) { return false; };
            }
        }
        // 到时停止必须仍被允许；运行中不依赖随机候选恰好抽中停止。
        for (auto& action : actions) {
            if (action.operation == camera_operation::stop_recording) {
                action.eligible = [](const camera_status& state) { return state.recording_running; };
            }
        }
        test_runner runner(control, artifacts, actions);
        test_config config; config.selected = test_case::monkey; config.operations = 3; config.interval_ms = 60000;
        check(runner.start_test(config).status == test_submission_status::accepted);
        auto now = test_runner::clock::now();
        // 以100ms推进；60秒是已完成操作后的间隔，不把在途命令伪造为超时。
        for (unsigned i = 0; !control.value.camera.recording_running && i < 3000; ++i) {
            runner.tick(now); control.complete(); now += std::chrono::milliseconds(100);
        }
        check(control.value.camera.recording_running);
        const auto submitted_at = now - std::chrono::milliseconds(100);
        runner.tick(now); // 读取开录结果。
        const auto submitted = control.submissions;
        runner.tick(submitted_at + std::chrono::milliseconds(999));
        check(control.submissions == submitted);
        runner.tick(submitted_at + std::chrono::milliseconds(1000));
        check(control.submissions == submitted + 1 && control.result->operation == camera_operation::stop_recording);
        control.complete(); now = submitted_at + std::chrono::milliseconds(1100);
        drive(runner, control, now);
        bool forced = false;
        for (const auto& step : runner.test_status().recent_steps) {
            if (step.forced) { forced = true; check(step.operation == "stop_recording" && step.action_number == 3); }
        }
        check(forced && artifacts.erased == 1 && runner.test_status().completed_operations == 3);
    }
    {
        endpoint control; files artifacts; test_runner runner(control, artifacts);
        test_config config; config.selected = test_case::monkey; config.operations = 1;
        control.bad_state = true; config.seed = 1; // 首动作准备预览，但替身不更新状态。
        check(runner.start_test(config).status == test_submission_status::accepted);
        auto now = test_runner::clock::now(); drive(runner, control, now);
        check(runner.test_status().state == test_state::failed && runner.test_status().completed_operations == 0);
    }
    {
        endpoint control; files artifacts; test_runner runner(control, artifacts);
        test_config config; config.selected = test_case::monkey; config.operations = 5;
        check(runner.start_test(config).status == test_submission_status::accepted);
        auto now = test_runner::clock::now();
        for (unsigned i = 0; runner.test_status().completed_operations == 0 && i < 30; ++i) {
            runner.tick(now); control.complete(); now += std::chrono::milliseconds(100);
        }
        check(runner.stop_test(runner.test_status().id)); drive(runner, control, now);
        check(runner.test_status().state == test_state::stopped && runner.test_status().completed_operations < 5);
    }
    test_config config;
    const std::multimap<std::string, std::string> form{{"case","preview_cycle"},{"rounds","10"},{"interval_ms","100"},{"active_ms","1000"}};
    check(parse_test_form(form, config));
    auto invalid = form; invalid.emplace("rounds", "1"); check(!parse_test_form(invalid, config));
    invalid = form; invalid.erase("rounds"); invalid.emplace("rounds", "4294967296"); check(!parse_test_form(invalid, config));
    invalid = form; invalid.erase("case"); invalid.emplace("case", "monkey"); check(!parse_test_form(invalid, config));
    const std::multimap<std::string, std::string> monkey{{"case","monkey"},{"operations","10"},{"seed","4294967295"},
        {"interval_ms","100"},{"active_ms","1000"}};
    check(parse_test_form(monkey, config) && config.operations == 10 && config.seed == 4294967295u);
    invalid = monkey; invalid.erase("seed"); check(!parse_test_form(invalid, config));
    invalid.emplace("seed", "0"); check(parse_test_form(invalid, config) && config.seed == 0);
    invalid.emplace("rounds", "10"); check(!parse_test_form(invalid, config));
    invalid = monkey; invalid.erase("seed"); invalid.emplace("seed", "4294967296"); check(!parse_test_form(invalid, config));
    invalid = monkey; invalid.erase("operations"); invalid.emplace("operations", "0"); check(!parse_test_form(invalid, config));
    invalid = monkey; invalid.erase("operations"); invalid.emplace("operations", "10001"); check(!parse_test_form(invalid, config));
    test_snapshot snapshot; snapshot.config = config; snapshot.algorithm_version = kMonkeyAlgorithmVersion;
    const auto json = test_status_json(snapshot, "safe");
    check(json.find("\"algorithm_version\":3") != std::string::npos && json.find("\"completed_operations\":0") != std::string::npos);

    return 0;
}

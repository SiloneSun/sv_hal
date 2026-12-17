#include "app/web/web_server.h"
#include "app/control/camera_availability.h"
#include "app/testing/test_control.h"
#include "app/web/http_config.h"
#include <httplib.h>
#include <atomic>
#include <cstdlib>
#include <mutex>
#include <string>

namespace {
void check(bool condition) { if (!condition) { std::abort(); } return; }

// 只替代协议边界，真实HTTP监听/请求解析/响应和线程生命周期均由生产实现执行。
class test_endpoint final : public sx_app::test_control {
public:
    sx_app::test_snapshot value;
    unsigned starts{0};
    sx_app::test_submission start_test(const sx_app::test_config& config) override {
        ++starts;
        if (value.active) { return {sx_app::test_submission_status::busy, value.id}; }
        value.config = config; value.id = 21; value.active = true; value.state = sx_app::test_state::preparing;
        return {sx_app::test_submission_status::accepted, 21};
    }
    bool stop_test(std::uint64_t id) override {
        if (!value.active || id != value.id) { return false; }
        value.stop_requested = true; return true;
    }
    sx_app::test_snapshot test_status() const override { return value; }
};

// Web测试只模拟App命令入口，不提供可供Web直接调用的云台控制对象。
class gimbal_endpoint {
public:
    sx_app::gimbal_command_reply submit(const sx_app::gimbal_command& command) {
        using operation = sx_app::app_gimbal_operation;
        last_command = command;
        if (command.operation == operation::acquire) { return {0, 0, 55}; }
        if (command.operation == operation::input) {
            ++inputs;
            const bool valid = command.token == 55 && command.sequence == 1 && command.yaw == 1 && command.speed == 0.5f;
            return {valid ? 0 : -4, 0, 0};
        }
        if (command.operation == operation::relinquish) {
            if (command.token == 55) { ++releases; }
            return {0, 0, 0};
        }
        ++commands; return {0, 123, 0};
    }
    sx_app::gimbal_snapshot snapshot() const {
        sx_app::gimbal_snapshot result; result.supported = true; result.accepting = true; return result;
    }
    sx_app::gimbal_command last_command;
    std::atomic<unsigned> commands{0}, inputs{0}, releases{0};
};

class control_endpoint final : public sx_app::application_control {
public:
    sx_app::submission submit(const sx_app::camera_command& command) override
    {
        std::lock_guard<std::mutex> lock(mutex);
        ++calls;
        operation = command.operation;
        last_command = command;
        if (reject) { return {sx_app::submission_status::queue_full, 0}; }
        return {sx_app::submission_status::accepted, 42};
    }
    std::optional<sx_app::camera_result> query_camera_command_result(std::uint64_t id) const override
    {
        if (id != 42) { return std::nullopt; }
        std::lock_guard<std::mutex> lock(mutex);
        sx_app::camera_result result{42, operation, sx_app::request_state::completed, hal::CONTROL_INVALID_STATE};
        if (operation == sx_app::camera_operation::query_recording_capabilities) {
            result.camera_status = 0;
            result.capabilities = sx_app::recording_capabilities{last_command.capability_query,
                {3840,2160,30,1}, {{hal::video_codec::H264,1920,1080,30,1,31457280}}};
        }
        return result;
    }
    sx_app::camera_control_snapshot query_camera_status() const override
    {
        sx_app::camera_control_snapshot value;
        value.camera.preview_prepared = true;
        value.camera.preview_resources_present = true;
        value.camera.sensor = hal::sensor_mode{3840, 2160, 30, 1};
        value.operations = sx_app::camera_availability(value);
        return value;
    }
    sx_app::test_submission submit(const sx_app::start_test_command& command) override {
        return tests ? tests->start_test(command.config) : sx_app::test_submission{};
    }
    bool submit(const sx_app::stop_test_command& command) override { return tests && tests->stop_test(command.id); }
    sx_app::gimbal_command_reply submit(const sx_app::gimbal_command& command) override {
        return gimbal ? gimbal->submit(command) : sx_app::gimbal_command_reply{hal::CONTROL_UNSUPPORTED, 0, 0};
    }
    std::optional<sx_app::test_snapshot> query_test_status() const override {
        return tests ? std::optional<sx_app::test_snapshot>{tests->test_status()} : std::nullopt;
    }
    sx_app::gimbal_snapshot query_gimbal_status() const override { return gimbal ? gimbal->snapshot() : sx_app::gimbal_snapshot{}; }
    test_endpoint* tests{nullptr};
    gimbal_endpoint* gimbal{nullptr};
    mutable std::mutex mutex;
    sx_app::camera_command last_command;
    unsigned calls{0};
    bool reject{false};
    sx_app::camera_operation operation{sx_app::camera_operation::stop_preview};
};

std::string session_from(const std::string& text)
{
    const auto start = text.find("\"session\":\"");
    check(start != std::string::npos);
    const auto begin = start + std::string("\"session\":\"").size();
    const auto end = text.find('"', begin);
    check(end != std::string::npos && end > begin);
    return text.substr(begin, end - begin);
}
}

int main()
{
    control_endpoint endpoint;
    sx_app::web_server web(endpoint);
    check(!web.start({"127.0.0.1", -1}));
    check(web.start({"127.0.0.1", 0}));
    check(web.running() && web.port() > 0);
    httplib::Client client("127.0.0.1", web.port());
    client.set_connection_timeout(2);
    client.set_read_timeout(2);
    auto page = client.Get("/");
    check(page && page->status == 200 && page->body.find("data-command=\"prepare_preview\"") != std::string::npos);
    auto status = client.Get("/api/status");
    check(status && status->status == 200 && status->body.find("\"width\":3840") != std::string::npos);
    check(status->body.find("\"start_preview\":{\"enabled\":true") != std::string::npos);
    check(status->body.find("\"start_recording\":{\"enabled\":false,\"reason\":\"not_prepared\"") != std::string::npos);
    const auto session = session_from(status->body);
    const httplib::Headers headers{{"X-SV-HAL-Session", session}};
    auto unavailable = client.Get("/api/tests/status");
    check(unavailable && unavailable->status == 503);
    auto script = client.Get("/testing.js");
    check(script && script->status == 200 && script->body.find("refreshTests") != std::string::npos);
    {
        test_endpoint tests;
        control_endpoint application; application.tests = &tests;
        sx_app::web_server testing_web(application);
        check(testing_web.start({"127.0.0.1", 0}));
        httplib::Client testing_client("127.0.0.1", testing_web.port());
        auto query_test_status = testing_client.Get("/api/tests/status");
        check(query_test_status && query_test_status->status == 200 && query_test_status->body.find("\"active\":false") != std::string::npos);
        const httplib::Headers testing_headers{{"X-SV-HAL-Session", session_from(query_test_status->body)}};
        const std::string form = "case=preview_cycle&rounds=2&interval_ms=100&active_ms=1000";
        auto bad_session = testing_client.Post("/api/tests/start", form, "application/x-www-form-urlencoded");
        check(bad_session && bad_session->status == 409);
        auto invalid_test = testing_client.Post("/api/tests/start", testing_headers, form+"&rounds=3", "application/x-www-form-urlencoded");
        check(invalid_test && invalid_test->status == 400 && tests.starts == 0);
        auto accepted_test = testing_client.Post("/api/tests/start", testing_headers, form, "application/x-www-form-urlencoded");
        check(accepted_test && accepted_test->status == 202 && tests.starts == 1);
        auto busy_test = testing_client.Post("/api/tests/start", testing_headers, form, "application/x-www-form-urlencoded");
        check(busy_test && busy_test->status == 409);
        auto old_id = testing_client.Post("/api/tests/stop", testing_headers, "id=20", "application/x-www-form-urlencoded");
        check(old_id && old_id->status == 409 && !tests.value.stop_requested);
        auto stopped_test = testing_client.Post("/api/tests/stop", testing_headers, "id=21", "application/x-www-form-urlencoded");
        check(stopped_test && stopped_test->status == 202 && tests.value.stop_requested);
        // 前一任务完成后接收Monkey严格参数；多余轮数字段和种子溢出均拒绝。
        tests.value.active = false;
        auto rotation_test = testing_client.Post("/api/tests/start", testing_headers,
            "case=rotation_cycle&rounds=2&interval_ms=100&active_ms=1000", "application/x-www-form-urlencoded");
        check(rotation_test && rotation_test->status == 202 && tests.value.config.selected == sx_app::test_case::rotation_cycle);
        tests.value.active = false;
        const std::string monkey_form = "case=monkey&operations=25&seed=4294967295&interval_ms=100&active_ms=1000";
        auto invalid_monkey = testing_client.Post("/api/tests/start", testing_headers, monkey_form+"&rounds=2", "application/x-www-form-urlencoded");
        check(invalid_monkey && invalid_monkey->status == 400);
        auto accepted_monkey = testing_client.Post("/api/tests/start", testing_headers, monkey_form, "application/x-www-form-urlencoded");
        check(accepted_monkey && accepted_monkey->status == 202 && tests.value.config.selected == sx_app::test_case::monkey &&
              tests.value.config.seed == 4294967295u && tests.value.config.operations == 25);
        auto monkey_status = testing_client.Get("/api/tests/status");
        check(monkey_status && monkey_status->status == 200 && monkey_status->body.find("\"seed\":4294967295") != std::string::npos &&
              monkey_status->body.find("\"completed_operations\":0") != std::string::npos);
        testing_web.stop();
    }

    {
        gimbal_endpoint gimbal;
        control_endpoint application; application.gimbal = &gimbal;
        sx_app::web_server with_gimbal(application);
        check(with_gimbal.start({"127.0.0.1", 0}));
        httplib::Client peer("127.0.0.1", with_gimbal.port());
        auto status = peer.Get("/api/gimbal/status"); check(status && status->status == 200);
        const httplib::Headers gimbal_headers{{"X-SV-HAL-Session", session_from(status->body)}};
        auto page = peer.Get("/gimbal"); check(page && page->status == 200 && page->body.find("停止手动移动") != std::string::npos);
        const auto gimbal_before = application.query_gimbal_status();
        check(gimbal_before.supported);
        auto missing_session = peer.Post("/api/gimbal/control", "operation=enable", "application/x-www-form-urlencoded");
        check(missing_session && missing_session->status == 409 && gimbal.commands == 0);
        auto extra = peer.Post("/api/gimbal/control", gimbal_headers, "operation=enable&extra=1", "application/x-www-form-urlencoded");
        check(extra && extra->status == 400 && gimbal.commands == 0);
        auto acquire = peer.Post("/api/gimbal/control", gimbal_headers, "operation=acquire", "application/x-www-form-urlencoded");
        check(acquire && acquire->status == 200 && acquire->body.find("55") != std::string::npos);
        auto input = peer.Post("/api/gimbal/control", gimbal_headers,
            "operation=input&token=55&sequence=1&yaw=100&pitch=0&roll=0&speed=50", "application/x-www-form-urlencoded");
        check(input && input->status == 200 && gimbal.inputs == 1);
        auto invalid = peer.Post("/api/gimbal/control", gimbal_headers,
            "operation=input&token=55&sequence=1&yaw=101&pitch=0&roll=0&speed=50", "application/x-www-form-urlencoded");
        check(invalid && invalid->status == 400 && gimbal.inputs == 1);
        auto duplicate = peer.Post("/api/gimbal/control", gimbal_headers,
            "operation=input&token=55&sequence=1&yaw=100&yaw=0&pitch=0&roll=0&speed=50", "application/x-www-form-urlencoded");
        check(duplicate && duplicate->status == 400 && gimbal.inputs == 1);
        auto accepted = peer.Post("/api/gimbal/control", gimbal_headers, "operation=stop", "application/x-www-form-urlencoded");
        check(accepted && accepted->status == 202 && gimbal.commands == 1);
        auto release = peer.Post("/api/gimbal/control", gimbal_headers, "operation=relinquish&token=55", "application/x-www-form-urlencoded");
        check(release && release->status == 200 && gimbal.releases == 1);
        with_gimbal.stop();
    }

    auto no_session = client.Post("/api/commands", "operation=start_preview", "application/x-www-form-urlencoded");
    check(no_session && no_session->status == 409);
    auto invalid = client.Post("/api/commands", headers, "operation=unknown", "application/x-www-form-urlencoded");
    check(invalid && invalid->status == 400);
    auto duplicate = client.Post("/api/commands", headers, "operation=start_preview&operation=stop_preview", "application/x-www-form-urlencoded");
    check(duplicate && duplicate->status == 400);
    auto oversized = client.Post("/api/commands", headers, std::string(2048, 'X'), "application/x-www-form-urlencoded");
    check(oversized && oversized->status == 413);
    {
        std::lock_guard<std::mutex> lock(endpoint.mutex);
        check(endpoint.calls == 0);
    }
    auto accepted = client.Post("/api/commands", headers, "operation=stop_preview", "application/x-www-form-urlencoded");
    check(accepted && accepted->status == 202 && accepted->body.find("\"id\":\"42\"") != std::string::npos);
    {
        std::lock_guard<std::mutex> lock(endpoint.mutex);
        check(endpoint.calls == 1 && endpoint.operation == sx_app::camera_operation::stop_preview);
        endpoint.reject = true;
    }
    auto busy = client.Post("/api/commands", headers, "operation=stop_preview", "application/x-www-form-urlencoded");
    check(busy && busy->status == 429);
    auto result = client.Get("/api/requests/42?session=" + session);
    check(result && result->status == 200 && result->body.find("\"camera_status\":-4") != std::string::npos);
    {
        std::lock_guard<std::mutex> lock(endpoint.mutex);
        endpoint.reject = false;
    }
    auto configured = client.Post("/api/commands", headers,
        "operation=prepare_recording&codec=H265&fps_num=30&fps_den=1&size_mode=explicit&width=1080&height=1920&bitrate_mode=explicit&bitrate_bps=20000000",
        "application/x-www-form-urlencoded");
    check(configured && configured->status == 202);
    {
        std::lock_guard<std::mutex> lock(endpoint.mutex);
        check(endpoint.last_command.recording.encoder.codec == hal::video_codec::H265 &&
              endpoint.last_command.recording.encoder.width == 1080 &&
              endpoint.last_command.recording.encoder.height == 1920 &&
              endpoint.last_command.recording.encoder.bitrate_bps == 20000000);
    }
    auto bad_parameters = client.Post("/api/commands", headers,
        "operation=prepare_recording&codec=H265&fps_num=30&fps_den=1&size_mode=automatic&bitrate_mode=explicit&bitrate_bps=4294967296",
        "application/x-www-form-urlencoded");
    check(bad_parameters && bad_parameters->status == 400);
    auto capability = client.Post("/api/commands", headers,
        "operation=query_recording_capabilities&codec=H264&fps_num=30&fps_den=1", "application/x-www-form-urlencoded");
    check(capability && capability->status == 202);
    const auto capability_result = client.Get("/api/requests/42?session=" + session);
    check(capability_result && capability_result->status == 200 &&
          capability_result->body.find("\"recommended_bitrate_bps\":31457280") != std::string::npos &&
          capability_result->body.find("\"capabilities\":{\"codec\":\"H264\"") != std::string::npos);
    auto unknown = client.Get("/api/requests/43?session=" + session);
    check(unknown && unknown->status == 404);
    auto overflow = client.Get("/api/requests/18446744073709551616?session=" + session);
    check(overflow && overflow->status == 400);
    auto stale = client.Get("/api/requests/42?session=old");
    check(stale && stale->status == 409);
    // 端口占用不得影响已运行的服务，也不得泄漏部分启动资源。
    sx_app::web_server occupied(endpoint);
    check(!occupied.start({"127.0.0.1", web.port()}));
    const auto still_running = client.Get("/api/status");
    check(still_running && still_running->status == 200);
    web.stop();
    check(!web.running() && web.port() == 0);
    web.stop();
    check(web.start({"127.0.0.1", 0}));
    httplib::Client restarted("127.0.0.1", web.port());
    auto current = restarted.Get("/api/status");
    check(current && current->status == 200 && session_from(current->body) != session);
    web.stop();
    return 0;
}

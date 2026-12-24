#include "web_server.h"
#include "web_page.h"
#include "recording_form.h"
#include "test_form.h"
#include "test_page.h"
#include "http_config.h"
#include "gimbal_routes.h"
#include <httplib.h>
#include "utils/logging.h"
#include <atomic>
#include <charconv>
#include <chrono>
#include <iomanip>
#include <random>
#include <locale>
#include <sstream>
#include <thread>
#include <utility>

namespace sx_app {
namespace {
constexpr std::size_t kHttpWorkers = 1;
constexpr std::size_t kHttpQueueCapacity = 8;
constexpr std::size_t kMaxPayloadBytes = 1024;
constexpr int kIoTimeoutSeconds = 2;

// 上游stop仅关闭运行中的监听socket；补充绑定成功但线程未启动/异常退出的清理。
// 依赖固定版本的protected svr_sock_，不修改上游源码。
class owned_server final : public httplib::Server {
public:
    void forget_failed_listener()
    {
        // v0.18.3 listen_internal正常返回false时已关闭监听fd，但未清原子值。
        // 避免析构时再次关闭可能已被别的线程复用的同号fd。
        svr_sock_.store(INVALID_SOCKET);
        return;
    }
    ~owned_server() override
    {
        const auto socket = svr_sock_.exchange(INVALID_SOCKET);
        if (socket != INVALID_SOCKET) {
            httplib::detail::shutdown_socket(socket);
            httplib::detail::close_socket(socket);
        }
    }
};

std::string new_session()
{
    std::random_device random;
    std::ostringstream output;
    output.imbue(std::locale::classic());
    output << std::hex << std::setfill('0');
    for (int i = 0; i < 4; ++i) { output << std::setw(8) << static_cast<std::uint32_t>(random()); }
    return output.str();
}

const char* state_name(request_state state)
{
    switch (state) {
    case request_state::queued: return "queued";
    case request_state::executing: return "executing";
    case request_state::completed: return "completed";
    case request_state::cancelled: return "cancelled";
    }
    return "unknown";
}

const char* codec_name(hal::video_codec codec)
{
    switch (codec) {
    case hal::video_codec::H264: return "H264";
    case hal::video_codec::H265: return "H265";
    case hal::video_codec::MJPEG: return "MJPEG";
    default: return "UNKNOWN";
    }
}

std::optional<camera_operation> operation_from_name(const std::string& name)
{
    if (name == "query_recording_capabilities") { return camera_operation::query_recording_capabilities; }
    if (name == "prepare_preview") { return camera_operation::prepare_preview; }
    if (name == "start_preview") { return camera_operation::start_preview; }
    if (name == "stop_preview") { return camera_operation::stop_preview; }
    if (name == "release_preview") { return camera_operation::release_preview; }
    if (name == "prepare_recording") { return camera_operation::prepare_recording; }
    if (name == "start_recording") { return camera_operation::start_recording; }
    if (name == "stop_recording") { return camera_operation::stop_recording; }
    if (name == "release_recording") { return camera_operation::release_recording; }
    if (name == "retry_reconfiguration") { return camera_operation::retry_reconfiguration; }
    return std::nullopt;
}

const char* operation_name(camera_operation operation)
{
    switch (operation) {
    case camera_operation::test_portrait: return "test_portrait";
    case camera_operation::test_landscape: return "test_landscape";
    case camera_operation::test_orientation_release: return "test_orientation_release";
    case camera_operation::prepare_preview: return "prepare_preview";
    case camera_operation::start_preview: return "start_preview";
    case camera_operation::stop_preview: return "stop_preview";
    case camera_operation::release_preview: return "release_preview";
    case camera_operation::prepare_recording: return "prepare_recording";
    case camera_operation::start_recording: return "start_recording";
    case camera_operation::stop_recording: return "stop_recording";
    case camera_operation::release_recording: return "release_recording";
    case camera_operation::retry_reconfiguration: return "retry_reconfiguration";
    case camera_operation::query_recording_capabilities: return "query_recording_capabilities";
    // 仅补齐App命令的状态名称，不向HTTP命令解析/页面开放这些操作。
    case camera_operation::start_uvc: return "start_uvc";
    case camera_operation::stop_uvc: return "stop_uvc";
    case camera_operation::request_uvc_keyframe: return "request_uvc_keyframe";
    case camera_operation::start_board_recording: return "start_board_recording";
    case camera_operation::stop_board_recording: return "stop_board_recording";
    case camera_operation::query_board_recording: return "query_board_recording";
    case camera_operation::query_exposure: return "query_exposure";
    case camera_operation::set_auto_exposure: return "set_auto_exposure";
    case camera_operation::set_exposure_time: return "set_exposure_time";
    }
    return "unknown";
}

const char* reason_name(availability_reason reason)
{
    switch (reason) {
    case availability_reason::exclusively_owned: return "exclusively_owned";
    case availability_reason::ready: return "ready";
    case availability_reason::closed: return "closed";
    case availability_reason::executing: return "executing";
    case availability_reason::rotating: return "rotating";
    case availability_reason::queued: return "queued";
    case availability_reason::state_unavailable: return "state_unavailable";
    case availability_reason::not_prepared: return "not_prepared";
    case availability_reason::already_prepared: return "already_prepared";
    case availability_reason::already_running: return "already_running";
    case availability_reason::not_running: return "not_running";
    case availability_reason::stop_first: return "stop_first";
    case availability_reason::no_resources: return "no_resources";
    case availability_reason::preview_cleanup_required: return "preview_cleanup_required";
    case availability_reason::recording_cleanup_required: return "recording_cleanup_required";
    case availability_reason::recovery_required: return "recovery_required";
    case availability_reason::recovery_unavailable: return "recovery_unavailable";
    case availability_reason::nothing_to_recover: return "nothing_to_recover";
    }
    return "state_unavailable";
}

void json_response(httplib::Response& response, int status, const std::string& body)
{
    response.status = status;
    response.set_header("Cache-Control", "no-store");
    response.set_header("X-Content-Type-Options", "nosniff");
    response.set_content(body, "application/json; charset=utf-8");
    return;
}

void error_response(httplib::Response& response, int status, const char* error)
{
    // error仅使用本模块固定文本，不把请求输入/异常文本直接拼入JSON。
    json_response(response, status, std::string("{\"error\":\"") + error + "\"}");
    return;
}

std::string status_json(const camera_control_snapshot& value, const std::string& session)
{
    // 输出只含布尔/数字和受控枚举/会话字符串，不需要引入通用JSON依赖。
    const auto& camera = value.camera;
    std::ostringstream output;
    output.imbue(std::locale::classic());
    output << std::boolalpha << "{\"session\":\"" << session << "\",\"accepting\":" << value.accepting
        << ",\"pending_requests\":" << value.pending_requests << ",\"active_request\":\"" << value.active_request
        << "\",\"exclusively_owned\":" << value.exclusively_owned
        << ",\"polling_rotation\":" << value.polling_rotation << ",\"revision\":\"" << value.revision
        << "\",\"state_query_status\":" << value.state_query_status
        << ",\"rotation_poll_status\":" << value.rotation_poll_status
        << ",\"camera\":{\"orientation_test_supported\":" << camera.orientation_test_supported
        << ",\"test_rotation\":" << (camera.test_rotation ? std::to_string(static_cast<unsigned>(*camera.test_rotation)) : "null")
        << ",\"preview_prepared\":" << camera.preview_prepared
        << ",\"preview_running\":" << camera.preview_running << ",\"recording_prepared\":" << camera.recording_prepared
        << ",\"recording_running\":" << camera.recording_running << ",\"recording_failed\":" << camera.recording_failed
        << ",\"preview_resources_present\":" << camera.preview_resources_present
        << ",\"recording_resources_present\":" << camera.recording_resources_present
        << ",\"preview_cleanup_required\":" << camera.preview_cleanup_required
        << ",\"recording_cleanup_required\":" << camera.recording_cleanup_required
        << ",\"preview_preparation_restore_pending\":" << camera.preview_preparation_restore_pending
        << ",\"source_restore_pending\":" << camera.source_restore_pending
        << ",\"preview_cleanup_status\":" << camera.preview_cleanup_status
        << ",\"recording_cleanup_status\":" << camera.recording_cleanup_status
        << ",\"reconfiguration_status\":" << camera.reconfiguration_status
        << ",\"automatic_reconfiguration_status\":" << camera.automatic_reconfiguration_status
        << ",\"sensor_query_status\":" << camera.sensor_query_status
        << ",\"preview_query_status\":" << camera.preview_query_status;
    output << ",\"sensor\":";
    if (camera.sensor) {
        const auto& mode = *camera.sensor;
        output << "{\"width\":" << mode.width << ",\"height\":" << mode.height << ",\"fps_num\":" << mode.fps_num
               << ",\"fps_den\":" << mode.fps_den << '}';
    } else { output << "null"; }
    output << ",\"preview_output\":";
    if (camera.preview_output) {
        output << "{\"width\":" << camera.preview_output->width << ",\"height\":" << camera.preview_output->height << '}';
    } else { output << "null"; }
    output << ",\"recording\":";
    if (camera.recording) {
        const auto& encoder = camera.recording->encoder;
        output << "{\"width\":" << encoder.width << ",\"height\":" << encoder.height
               << ",\"codec\":\"" << codec_name(encoder.codec) << "\",\"bitrate_bps\":" << encoder.bitrate_bps << '}';
    } else { output << "null"; }
    output << "},\"operations\":{";
    bool first = true;
    for (const auto& operation : value.operations) {
        if (!first) { output << ','; }
        first = false;
        output << '\"' << operation_name(operation.operation) << "\":{\"enabled\":" << operation.enabled
               << ",\"reason\":\"" << reason_name(operation.reason) << "\"}";
    }
    output << "}}";
    return output.str();
}
}

class web_server::implementation {
public:
    explicit implementation(application_control& endpoint)
        : application(endpoint), session(new_session()), gimbal_http(endpoint, session, accepting)
    {
        // 上游Linux默认启用SO_REUSEPORT，会让两个进程共同占用同一控制端口。
        // 本模块只允许一个监听者，SO_REUSEADDR仍允许正常停止后快速重启。
        server.set_socket_options([](socket_t socket) {
            const int enabled = 1;
            // 不在上游socket选项回调抛异常，其内部此时尚未移交fd所有权。
            (void)::setsockopt(socket, SOL_SOCKET, SO_REUSEADDR, &enabled, sizeof(enabled));
        });
        server.new_task_queue = [] { return new httplib::ThreadPool(kHttpWorkers, kHttpQueueCapacity); };
        server.set_payload_max_length(kMaxPayloadBytes);
        server.set_read_timeout(kIoTimeoutSeconds);
        server.set_write_timeout(kIoTimeoutSeconds);
        server.set_keep_alive_max_count(1);
        server.set_keep_alive_timeout(1);
        server.set_exception_handler([](const httplib::Request&, httplib::Response& response, std::exception_ptr) {
            SV_LOG_ERROR("web", "HTTP request processing failed");
            error_response(response, 500, "request_processing_failed");
        });
        gimbal_http.attach(server);
        server.Get("/", [](const httplib::Request&, httplib::Response& response) {
            response.set_header("Cache-Control", "no-store");
            response.set_header("X-Content-Type-Options", "nosniff");
            response.set_header("X-Frame-Options", "DENY");
            response.set_content(kCameraWebPage, "text/html; charset=utf-8");
        });
        server.Get("/api/status", [this](const httplib::Request&, httplib::Response& response) {
            json_response(response, 200, status_json(application.query_camera_status(), session));
        });
        server.Get("/testing.js", [](const httplib::Request&, httplib::Response& response) {
            response.set_header("Cache-Control", "no-store");
            response.set_header("X-Content-Type-Options", "nosniff");
            response.set_content(kTestPageScript, "application/javascript; charset=utf-8");
        });
        server.Get("/api/tests/status", [this](const httplib::Request&, httplib::Response& response) {
            const auto status = application.query_test_status();
            if (!status) { error_response(response, 503, "testing_unavailable"); return; }
            json_response(response, 200, test_status_json(*status, session));
        });
        server.Post("/api/tests/start", [this](const httplib::Request& request, httplib::Response& response) {
            if (!test_request_allowed(request, response)) { return; }
            test_config config;
            if (!parse_test_form(request.params, config)) { error_response(response, 400, "invalid_test_parameters"); return; }
            const auto result = application.submit(start_test_command{config});
            if (result.status == test_submission_status::accepted) {
                json_response(response, 202, "{\"session\":\"" + session + "\",\"id\":\"" + std::to_string(result.id) + "\"}");
            } else if (result.status == test_submission_status::invalid) { error_response(response, 400, "invalid_test_parameters"); }
            else { error_response(response, 409, "test_or_camera_busy_check_status"); }
        });
        server.Post("/api/tests/stop", [this](const httplib::Request& request, httplib::Response& response) {
            if (!test_request_allowed(request, response)) { return; }
            const auto text = request.get_param_value("id");
            std::uint64_t id = 0;
            const auto parsed = std::from_chars(text.data(), text.data() + text.size(), id);
            if (request.params.size() != 1 || request.get_param_value_count("id") != 1 || !id ||
                parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) {
                error_response(response, 400, "invalid_test_id"); return;
            }
            if (!application.submit(stop_test_command{id})) { error_response(response, 409, "test_not_active_or_id_changed"); return; }
            json_response(response, 202, "{\"session\":\"" + session + "\",\"id\":\"" + std::to_string(id) + "\"}");
        });
        server.Post("/api/commands", [this](const httplib::Request& request, httplib::Response& response) {
            submit_command(request, response);
        });
        server.Get(R"(/api/requests/([0-9]+))", [this](const httplib::Request& request, httplib::Response& response) {
            query_result(request, response);
        });
    }

    ~implementation()
    {
        stop();
    }

    bool test_request_allowed(const httplib::Request& request, httplib::Response& response)
    {
        if (!accepting.load() || !application.query_test_status()) { error_response(response, 503, "testing_unavailable"); return false; }
        if (request.get_header_value("X-SV-HAL-Session") != session) {
            error_response(response, 409, "session_changed_refresh_status"); return false;
        }
        if (request.get_header_value("Content-Type") != "application/x-www-form-urlencoded") {
            error_response(response, 400, "expected_form_parameters"); return false;
        }
        return true;
    }

    void submit_command(const httplib::Request& request, httplib::Response& response)
    {
        if (!accepting.load()) { error_response(response, 503, "web_stopping"); return; }
        // 会话头同时防止旧页面在服务重启后误用请求编号；不配置跨域访问。
        if (request.get_header_value("X-SV-HAL-Session") != session) {
            error_response(response, 409, "session_changed_refresh_status"); return;
        }
        const auto content_type = request.get_header_value("Content-Type");
        if (content_type != "application/x-www-form-urlencoded" ||
            request.get_param_value_count("operation") != 1) {
            error_response(response, 400, "expected_one_operation_form_field"); return;
        }
        const auto operation = operation_from_name(request.get_param_value("operation"));
        if (!operation) { error_response(response, 400, "unknown_operation"); return; }
        camera_command command;
        command.operation = *operation;
        if (!parse_recording_form(request.params, command)) {
            error_response(response, 400, "invalid_recording_parameters"); return;
        }
        const auto result = application.submit(command);
        if (result.status == submission_status::accepted) {
            json_response(response, 202, "{\"session\":\"" + session + "\",\"id\":\"" + std::to_string(result.id) +
                          "\",\"state\":\"queued\"}");
        } else if (result.status == submission_status::exclusively_owned) {
            error_response(response, 409, "camera_exclusively_owned_by_task");
        } else if (result.status == submission_status::queue_full) {
            error_response(response, 429, "camera_queue_full");
        } else if (result.status == submission_status::invalid_command) {
            error_response(response, 400, "invalid_command");
        } else { error_response(response, 503, "camera_control_unavailable"); }
        return;
    }

    void query_result(const httplib::Request& request, httplib::Response& response)
    {
        if (request.get_param_value_count("session") != 1 || request.get_param_value("session") != session) {
            error_response(response, 409, "session_changed_refresh_status"); return;
        }
        const std::string text = request.matches[1];
        std::uint64_t id = 0;
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), id);
        if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || id == 0) {
            error_response(response, 400, "invalid_request_id"); return;
        }
        const auto value = application.query_camera_command_result(id);
        if (!value) { error_response(response, 404, "request_unknown_or_expired"); return; }
        const std::string status = value->camera_status ? std::to_string(*value->camera_status) : "null";
        std::ostringstream output;
        output.imbue(std::locale::classic());
        output << "{\"session\":\"" << session << "\",\"id\":\"" << value->id
               << "\",\"state\":\"" << state_name(value->state) << "\",\"camera_status\":" << status;
        if (value->state == request_state::completed && value->camera_status == 0 && value->capabilities) {
            const auto& caps = *value->capabilities;
            output << ",\"capabilities\":{\"codec\":\"" << codec_name(caps.query.codec)
                   << "\",\"fps_num\":" << caps.query.fps_num << ",\"fps_den\":" << caps.query.fps_den
                   << ",\"sensor\":{\"width\":" << caps.sensor.width << ",\"height\":" << caps.sensor.height << "},\"profiles\":[";
            bool first = true;
            for (const auto& profile : caps.profiles) {
                if (!first) { output << ','; }
                first = false;
                output << "{\"width\":" << profile.width << ",\"height\":" << profile.height
                       << ",\"recommended_bitrate_bps\":" << profile.recommended_bitrate_bps << '}';
            }
            output << "]}";
        }
        output << '}';
        json_response(response, 200, output.str());
        return;
    }

    void stop()
    {
        accepting.store(false);
        if (thread.joinable()) {
            server.stop();
            thread.join(); // listen返回前等待HTTP任务线程结束；回调不等待camera执行。
        }
        return;
    }

    application_control& application;
    const std::string session;
    owned_server server;
    std::atomic<bool> accepting{false};
    gimbal_routes gimbal_http;
    std::thread thread;
    int bound_port{0};
};

web_server::web_server(application_control& application) : m_application(application) {}
web_server::~web_server() { stop(); }

bool web_server::start(const web_config& config)
{
    if (m_impl || config.bind_address.empty() || config.port < 0 || config.port > 65535) { return false; }
    try {
        auto created = std::make_unique<implementation>(m_application);
        if (config.port == 0) { created->bound_port = created->server.bind_to_any_port(config.bind_address); }
        else if (created->server.bind_to_port(config.bind_address, config.port)) { created->bound_port = config.port; }
        if (created->bound_port <= 0) {
            SV_LOG_ERROR("web", "Failed to bind HTTP server: %s:%d", config.bind_address.c_str(), config.port);
            return false;
        }
        auto* runtime = created.get();
        runtime->accepting.store(true);
        runtime->thread = std::thread([runtime] {
            try {
                if (!runtime->server.listen_after_bind()) {
                    runtime->server.forget_failed_listener();
                    SV_LOG_ERROR("web", "HTTP listener stopped with an error");
                }
            } catch (...) { SV_LOG_ERROR("web", "HTTP listener failed with an exception"); }
            runtime->accepting.store(false);
            runtime->server.decommission();
        });
        runtime->server.wait_until_ready();
        if (!runtime->server.is_running()) { return false; }
        SV_LOG_INFO("web", "HTTP control listening on %s:%d", config.bind_address.c_str(), runtime->bound_port);
        m_impl = std::move(created);
        return true;
    } catch (...) {
        SV_LOG_ERROR("web", "Failed to start HTTP control");
        return false;
    }
}

void web_server::stop()
{
    m_impl.reset();
    return;
}

bool web_server::running() const { return m_impl && m_impl->server.is_running() && m_impl->accepting.load(); }
int web_server::port() const { return m_impl ? m_impl->bound_port : 0; }
}

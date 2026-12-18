#include "hid_app_endpoint.h"
#include "hid_json.h"
#include "utils/logging.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
namespace sx_app::snh {
namespace {
constexpr std::size_t kReplayCapacity = 64;
constexpr double kMaxSafeInteger = 9007199254740991.0;
const char* request_state_name(request_state state)
{
    switch (state) {
    case request_state::queued: return "queued";
    case request_state::executing: return "executing";
    case request_state::completed: return "completed";
    case request_state::cancelled: return "cancelled";
    }
    return "cancelled";
}
int submission_error(submission_status state)
{
    switch (state) {
    case submission_status::accepted: return hal::CONTROL_OK;
    case submission_status::queue_full:
    case submission_status::exclusively_owned: return hal::CONTROL_WOULD_BLOCK;
    case submission_status::invalid_command: return hal::CONTROL_INVALID_ARGUMENT;
    default: return hal::CONTROL_INVALID_STATE;
    }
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
}
app_endpoint::app_endpoint(application_control& app, std::uint32_t seed) : app(app), session_seed(seed) {}
app_endpoint::~app_endpoint() { reset(); }
void app_endpoint::release_lease()
{
    if (owned_token) {
        try {
            gimbal_command command; command.operation = app_gimbal_operation::relinquish; command.token = owned_token;
            const auto result = app.submit(command);
            if (result.status) { SV_LOG_WARN("hid.app", "lease release unconfirmed status=%d", result.status); }
        } catch (...) { SV_LOG_WARN("hid.app", "lease release threw; rely on device input timeout"); }
    }
    owned_token = 0; return;
}
void app_endpoint::reset()
{
    release_lease(); established = false; high_water = 0; session = 0; records.clear(); camera_requests.clear(); return;
}
std::optional<message> app_endpoint::handle(const message& request)
{
    if (request.kind != 1 || !request.request_id || request.body.size() > kMaxMessageBytes) { return std::nullopt; }
    message response{2, request.command, request.request_id, session, {}};
    if (request.command == kHello && request.session == 0) {
        auto value = parse_request(request.body);
        if (!value) { response.body = status_reply(hal::CONTROL_INVALID_ARGUMENT); return response; }
        response.body = hello(value.get()); response.session = session; return response;
    }
    if (!established || request.session != session) { response.body = status_reply(hal::CONTROL_VERSION_MISMATCH); return response; }
    const auto previous = std::find_if(records.begin(), records.end(), [&request](const record& value) { return value.id == request.request_id; });
    if (previous != records.end()) {
        response.body = previous->command == request.command && previous->body == request.body
            ? previous->reply : status_reply(hal::CONTROL_INVALID_ARGUMENT);
        return response;
    }
    if (request.request_id <= high_water) { response.body = status_reply(hal::CONTROL_INVALID_STATE); return response; }
    // 先登记再进入业务，内存/序列化异常也不能让重发命令再次操作硬件。
    records.push_back({request.request_id, request.command, request.body, status_reply(hal::CONTROL_INVALID_STATE)});
    high_water = request.request_id;
    if (records.size() > kReplayCapacity) { records.pop_front(); }
    try {
        auto value = parse_request(request.body);
        if (!value) { response.body = status_reply(hal::CONTROL_INVALID_ARGUMENT); }
        else switch (request.command) {
        case kStatus: response.body = fields(value.get(), {}) ? status() : status_reply(hal::CONTROL_INVALID_ARGUMENT); break;
        case kCamera: response.body = camera(value.get()); break;
        case kCameraResult: response.body = camera_result(value.get()); break;
        case kGimbal: response.body = gimbal(value.get()); break;
        default: response.body = status_reply(hal::CONTROL_UNSUPPORTED); break;
        }
    } catch (const std::bad_alloc&) { response.body = status_reply(hal::CONTROL_NO_MEMORY); }
      catch (...) { response.body = status_reply(hal::CONTROL_INVALID_STATE); }
    records.back().reply = response.body; return response;
}
std::string app_endpoint::hello(const cJSON* request)
{
    std::string protocol, host;
    if (!fields(request, {"protocol", "host"}) || !text_field(request, "protocol", protocol) || protocol != "SNH/1" ||
        !text_field(request, "host", host) || host.empty() || host.size() > 128) { return status_reply(hal::CONTROL_VERSION_MISMATCH); }
    const auto gimbal = app.query_gimbal_status();
    // 浏览器关闭HID句柄未必造成USB物理断开，hello主动轮换会话，允许主机请求号重置。
    reset(); if (++session_seed == 0) { ++session_seed; } session = session_seed;
    auto result = new_object();
    add_text(result.get(), "name", "SN Camera"); add_text(result.get(), "firmware", "sv_hal-SNH1");
    add_text(result.get(), "protocol", "SNH/1");
    json capabilities(cJSON_CreateArray()); if (!capabilities) { throw std::bad_alloc(); }
    json camera_name(cJSON_CreateString("camera")); if (!camera_name || !cJSON_AddItemToArray(capabilities.get(), camera_name.get())) { throw std::bad_alloc(); } camera_name.release();
    if (gimbal.supported) {
        json name(cJSON_CreateString("gimbal")); if (!name || !cJSON_AddItemToArray(capabilities.get(), name.get())) { throw std::bad_alloc(); } name.release();
    }
    add_object(result.get(), "capabilities", std::move(capabilities));
    add_number(result.get(), "updateMs", gimbal.timing.update_ms);
    add_number(result.get(), "inputTimeoutMs", gimbal.timing.input_timeout_ms);
    auto body = serialize(result.get()); established = true; return body;
}
std::string app_endpoint::status()
{
    const auto camera_state = app.query_camera_status(); const auto gimbal = app.query_gimbal_status();
    if (camera_state.state_query_status) { return status_reply(camera_state.state_query_status); }
    const auto& c = camera_state.camera;
    auto result = new_object(), camera = new_object(), g = new_object();
    add_bool(camera.get(), "previewPrepared", c.preview_prepared); add_bool(camera.get(), "previewRunning", c.preview_running);
    add_bool(camera.get(), "recordingPrepared", c.recording_prepared); add_bool(camera.get(), "recordingRunning", c.recording_running);
    add_text(camera.get(), "sensor", c.sensor ? std::to_string(c.sensor->width) + " x " + std::to_string(c.sensor->height) +
        " / " + std::to_string(c.sensor->fps_num) + "/" + std::to_string(c.sensor->fps_den) + " fps" : "not prepared");
    add_text(camera.get(), "preview", c.preview_output ? std::to_string(c.preview_output->width) + " x " + std::to_string(c.preview_output->height) : "not prepared");
    add_text(camera.get(), "encoder", c.recording ? std::string(codec_name(c.recording->encoder.codec)) + " / " +
        std::to_string(c.recording->encoder.width) + " x " + std::to_string(c.recording->encoder.height) : "automatic");
    add_bool(camera.get(), "busy", !camera_state.accepting || camera_state.active_request || camera_state.pending_requests || camera_state.polling_rotation ||
        camera_state.exclusively_owned || c.preview_cleanup_required || c.recording_cleanup_required || c.source_restore_pending || c.preview_preparation_restore_pending || c.automatic_reconfiguration_status != 0);
    add_bool(g.get(), "initialized", gimbal.device.initialized); add_bool(g.get(), "motorsKnown", gimbal.device.motors_known);
    add_bool(g.get(), "motorsEnabled", gimbal.device.motors_enabled); add_bool(g.get(), "owned", gimbal.owned);
    add_bool(g.get(), "linkFault", gimbal.device.link_fault); add_bool(g.get(), "stopUnconfirmed", gimbal.stop_unconfirmed);
    add_number(g.get(), "minimumSpeed", gimbal.capabilities.minimum_speed); add_bool(g.get(), "busy", gimbal.busy || !gimbal.accepting);
    add_text(g.get(), "completedId", std::to_string(gimbal.completed_id)); add_number(g.get(), "completedStatus", gimbal.completed_status);
    add_object(result.get(), "camera", std::move(camera)); add_object(result.get(), "gimbal", std::move(g));
    return serialize(result.get());
}
std::string app_endpoint::camera(const cJSON* request)
{
    std::string operation;
    if (!fields(request, {"operation"}) || !text_field(request, "operation", operation)) { return status_reply(hal::CONTROL_INVALID_ARGUMENT); }
    const std::array<std::pair<const char*, camera_operation>, 8> operations{{
        {"prepare_preview", camera_operation::prepare_preview}, {"start_preview", camera_operation::start_preview},
        {"stop_preview", camera_operation::stop_preview}, {"release_preview", camera_operation::release_preview},
        {"prepare_recording", camera_operation::prepare_recording}, {"start_recording", camera_operation::start_recording},
        {"stop_recording", camera_operation::stop_recording}, {"release_recording", camera_operation::release_recording}}};
    const auto found = std::find_if(operations.begin(), operations.end(), [&operation](const auto& item) { return operation == item.first; });
    if (found == operations.end()) { return status_reply(hal::CONTROL_UNSUPPORTED); }
    camera_command command; command.operation = found->second; const auto submitted = app.submit(command);
    if (submitted.status != submission_status::accepted) { return status_reply(submission_error(submitted.status)); }
    camera_requests.push_back(submitted.id);
    if (camera_requests.size() > kReplayCapacity) { camera_requests.pop_front(); }
    auto reply = new_object(); add_number(reply.get(), "status", 0); add_text(reply.get(), "id", std::to_string(submitted.id));
    add_text(reply.get(), "state", "queued"); return serialize(reply.get());
}
std::string app_endpoint::camera_result(const cJSON* request)
{
    std::uint64_t id = 0;
    if (!fields(request, {"id"}) || !id_field(request, "id", id)) { return status_reply(hal::CONTROL_INVALID_ARGUMENT); }
    if (std::find(camera_requests.begin(), camera_requests.end(), id) == camera_requests.end()) { return status_reply(hal::CONTROL_INVALID_STATE); }
    const auto value = app.query_camera_command_result(id);
    if (!value || (value->state == request_state::completed && !value->camera_status)) { return status_reply(hal::CONTROL_INVALID_STATE); }
    auto reply = new_object(); add_number(reply.get(), "status", 0); add_text(reply.get(), "id", std::to_string(value->id));
    add_text(reply.get(), "state", request_state_name(value->state));
    if (value->state == request_state::completed) { add_number(reply.get(), "result", *value->camera_status); }
    return serialize(reply.get());
}
std::string app_endpoint::gimbal(const cJSON* request)
{
    std::string operation;
    if (!text_field(request, "operation", operation)) { return status_reply(hal::CONTROL_INVALID_ARGUMENT); }
    gimbal_command command;
    if (operation == "input") {
        double sequence = 0, yaw = 0, pitch = 0, roll = 0, speed = 0;
        if (!fields(request, {"operation", "token", "sequence", "yaw", "pitch", "roll", "speed"}) ||
            !id_field(request, "token", command.token) || !owned_token || command.token != owned_token ||
            !number_field(request, "sequence", 1, kMaxSafeInteger, sequence) || std::floor(sequence) != sequence ||
            !number_field(request, "yaw", -1, 1, yaw) || !number_field(request, "pitch", -1, 1, pitch) ||
            !number_field(request, "roll", -1, 1, roll) || !number_field(request, "speed", 0, 1, speed)) { return status_reply(hal::CONTROL_INVALID_ARGUMENT); }
        command.operation = app_gimbal_operation::input; command.sequence = static_cast<std::uint64_t>(sequence);
        command.yaw = static_cast<float>(yaw); command.pitch = static_cast<float>(pitch); command.roll = static_cast<float>(roll); command.speed = static_cast<float>(speed);
    } else if (operation == "relinquish") {
        if (!fields(request, {"operation", "token"}) || !id_field(request, "token", command.token)) { return status_reply(hal::CONTROL_INVALID_ARGUMENT); }
        if (command.token != owned_token) { return status_reply(0); }
        command.operation = app_gimbal_operation::relinquish;
    } else {
        if (!fields(request, {"operation"})) { return status_reply(hal::CONTROL_INVALID_ARGUMENT); }
        if (operation == "initialize") { command.operation = app_gimbal_operation::initialize; }
        else if (operation == "release") { command.operation = app_gimbal_operation::release; }
        else if (operation == "enable") { command.operation = app_gimbal_operation::enable; }
        else if (operation == "disable") { command.operation = app_gimbal_operation::disable; }
        else if (operation == "recenter") { command.operation = app_gimbal_operation::recenter; }
        else if (operation == "stop") { command.operation = app_gimbal_operation::stop; }
        else if (operation == "refresh") { command.operation = app_gimbal_operation::refresh; }
        else if (operation == "acquire") { command.operation = app_gimbal_operation::acquire; }
        else { return status_reply(hal::CONTROL_UNSUPPORTED); }
    }
    const auto submitted = app.submit(command);
    if (submitted.status) { return status_reply(submitted.status); }
    if (command.operation == app_gimbal_operation::acquire) { owned_token = submitted.token; }
    else if (command.operation != app_gimbal_operation::input) { owned_token = 0; }
    auto reply = new_object(); add_number(reply.get(), "status", 0);
    if (submitted.id) { add_text(reply.get(), "id", std::to_string(submitted.id)); }
    if (submitted.token) { add_text(reply.get(), "token", std::to_string(submitted.token)); }
    return serialize(reply.get());
}
}

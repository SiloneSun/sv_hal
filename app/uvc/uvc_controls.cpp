#include "uvc_protocol_adapter.h"
#include "utils/logging.h"
#include <algorithm>
#include <cstring>
#include <random>
#include <limits>
namespace sx_app {
namespace {
constexpr std::size_t kWireSize = 64;
constexpr unsigned kTimeUnitUs = 100;
constexpr unsigned kTurnBackOperation = 12;
constexpr unsigned kTurnBackCapabilityBit = 7;
constexpr unsigned kStartRecording = 13, kStopRecording = 14, kRecordingStatus = 15;
constexpr unsigned kRecordingSupportedBit = 8, kRecordingActiveBit = 9, kH264StreamingBit = 10;
std::uint64_t read_le(const std::uint8_t* p, unsigned count)
{
    std::uint64_t v = 0;
    for (unsigned i = 0; i < count; ++i) { v |= std::uint64_t(p[i]) << (8 * i); }
    return v;
}
void write_le(std::uint8_t* p, std::uint64_t v, unsigned count)
{
    for (unsigned i = 0; i < count; ++i) { p[i] = v >> (8 * i); }
    return;
}
std::uint64_t new_session()
{
    std::random_device random;
    const auto value = (std::uint64_t(random()) << 32) ^ random();
    return value ? value : 1;
}
}
int uvc_protocol_adapter::run_camera_control(const camera_command& command, std::optional<hal::exposure_status>& exposure)
{
    const auto accepted = app.submit(command);
    if (accepted.status != submission_status::accepted) { return hal::CONTROL_RESOURCE_BUSY; }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(800);
    for (;;) {
        const auto result = app.query_camera_command_result(accepted.id);
        if (!result) { return hal::CONTROL_INVALID_STATE; }
        if (result->state == request_state::completed || result->state == request_state::cancelled) {
            exposure = result->exposure;
            return result->camera_status.value_or(hal::CONTROL_INVALID_STATE);
        }
        std::unique_lock<std::mutex> lock(mutex);
        if (closing) { return hal::CONTROL_INVALID_STATE; }
        if (std::chrono::steady_clock::now() >= deadline) {
            // 已入队请求不自动重发；超时不代表该请求未执行。
            SV_LOG_WARN("uvc.control", "camera control timeout id=%llu; outcome unknown", (unsigned long long)accepted.id);
            return hal::CONTROL_TIMED_OUT;
        }
        changed.wait_for(lock, std::chrono::milliseconds(5));
    }
}
int uvc_protocol_adapter::control(hal::uvc_control_target target, hal::uvc_control_query query,
    std::uint8_t* data, std::size_t& length)
{
    std::lock_guard<std::mutex> guard(control_mutex);
    { std::lock_guard<std::mutex> lock(mutex); if (closing) { return hal::CONTROL_INVALID_STATE; } }
    using Q = hal::uvc_control_query;
    const bool vendor = target == hal::uvc_control_target::vendor;
    const bool mode = target == hal::uvc_control_target::auto_exposure;
    const std::size_t size = vendor ? kWireSize : mode ? 1 : 4;
    if (!data) { return hal::CONTROL_INVALID_ARGUMENT; }
    if (query == Q::length) {
        if (length != 2) { return hal::CONTROL_INVALID_ARGUMENT; }
        write_le(data, size, 2); return 0;
    }
    if (query == Q::info) {
        if (length != 1) { return hal::CONTROL_INVALID_ARGUMENT; }
        data[0] = 3; return 0; // 支持GET/SET；实际设置仍检查当前模式/资源。
    }
    if (length != size) { return hal::CONTROL_INVALID_ARGUMENT; }
    if (vendor) {
        if (query != Q::current && query != Q::set) { return hal::CONTROL_UNSUPPORTED; }
        return vendor_control(data, length, query == Q::set);
    }
    camera_command command;
    std::optional<hal::exposure_status> value;
    if (query == Q::set) {
        const auto input = read_le(data, size);
        if (mode) {
            if (input != 1 && input != 8) { return hal::CONTROL_INVALID_ARGUMENT; }
            command.operation = camera_operation::set_auto_exposure;
            command.auto_exposure = input == 8;
        } else {
            if (input > std::numeric_limits<std::uint32_t>::max() / kTimeUnitUs) { return hal::CONTROL_INVALID_ARGUMENT; }
            command.operation = camera_operation::set_exposure_time;
            command.exposure_us = input * kTimeUnitUs;
        }
        const int status = run_camera_control(command, value);
        SV_LOG_INFO("uvc.control", "exposure SET target=%d value=%llu status=%d", int(target), (unsigned long long)input, status);
        return status;
    }
    // 模式/步进/默认值不需要创建ISP；当前值和范围由App实际查询。
    if (mode) {
        if (query == Q::resolution) { data[0] = 9; return 0; } // Manual=1, Aperture priority=8。
        if (query == Q::defaults) { data[0] = 8; return 0; }
        if (query != Q::current) { return hal::CONTROL_UNSUPPORTED; }
    } else if (query == Q::resolution) { write_le(data, 1, 4); return 0; }
    command.operation = camera_operation::query_exposure;
    const int status = run_camera_control(command, value);
    if (status != 0 || !value) { return status ? status : hal::CONTROL_INVALID_STATE; }
    if (mode) { data[0] = value->automatic ? 8 : 1; return 0; }
    std::uint32_t us;
    switch (query) {
    case Q::current: us = value->time_us; break;
    case Q::minimum: us = value->minimum_us; break;
    case Q::maximum: us = value->maximum_us; break;
    case Q::defaults: us = std::min(std::uint32_t(10000), value->maximum_us); break;
    default: return hal::CONTROL_UNSUPPORTED;
    }
    write_le(data, std::max(std::uint32_t(1), us / kTimeUnitUs), 4);
    return 0;
}
void uvc_protocol_adapter::control_disconnected()
{
    std::lock_guard<std::mutex> guard(control_mutex);
    if (control_token) {
        gimbal_command command;
        command.operation = app_gimbal_operation::relinquish;
        command.token = control_token;
        app.submit(command);
    }
    control_token = control_session = control_sequence = control_request_id = recording_request_id = 0;
    last_control_reply = {}; last_control_request = {};
    return;
}
int uvc_protocol_adapter::vendor_control(std::uint8_t* data, std::size_t&, bool set)
{
    // SVC1: [magic4,op1,reserved3,session8,request4,axes6,speed2,reserved36].
    // 回复: magic/op/session/request，status@20,id@24,completed@32,
    // completed_status@40,flags@44。所有整数小端，轴/速度为千分比。
    if (!set) {
        if (!control_session) {
            std::memset(data, 0, kWireSize); std::memcpy(data, "SVC1", 4);
        } else { std::copy(last_control_reply.begin(), last_control_reply.end(), data); }
        return 0;
    }
    if (std::memcmp(data, "SVC1", 4) || data[5] || data[6] || data[7] ||
        std::any_of(data + 28, data + kWireSize, [](std::uint8_t b) { return b != 0; })) { return hal::CONTROL_INVALID_ARGUMENT; }
    const auto op = data[4];
    const auto session = read_le(data + 8, 8);
    const auto request = std::uint32_t(read_le(data + 16, 4));
    if (!request || op > kRecordingStatus) { return hal::CONTROL_INVALID_ARGUMENT; }
    if (op != 0 && (!control_session || session != control_session)) { return hal::CONTROL_INVALID_STATE; }
    if (op == 0 && session) { return hal::CONTROL_INVALID_ARGUMENT; }
    if (op != 9 && std::any_of(data + 20, data + 28, [](std::uint8_t b) { return b != 0; })) { return hal::CONTROL_INVALID_ARGUMENT; }
    // 完全相同的重复请求只回缓存，不重复执行/续期；旧编号拒绝。
    if (request == control_request_id && std::equal(last_control_request.begin(), last_control_request.end(), data)) { return 0; }
    if (op != 0 && request <= control_request_id) { return hal::CONTROL_INVALID_ARGUMENT; }
    gimbal_command command;
    int status = 0;
    std::uint64_t id = 0;
    std::copy(data, data + kWireSize, last_control_request.begin());
    control_request_id = request; // 先登记再执行，异常/失败不自动重做。
    if (op == 0) {
        if (control_token) {
            command.operation = app_gimbal_operation::relinquish; command.token = control_token; app.submit(command);
        }
        control_token = control_sequence = recording_request_id = 0;
        control_session = new_session();
    } else if (op == kStartRecording || op == kStopRecording) {
        camera_command recording;
        recording.operation = op == kStartRecording ? camera_operation::start_board_recording : camera_operation::stop_board_recording;
        const auto accepted = app.submit(recording);
        switch (accepted.status) {
        case submission_status::accepted: status = hal::CONTROL_OK; id = recording_request_id = accepted.id; break;
        case submission_status::queue_full: status = hal::CONTROL_WOULD_BLOCK; break;
        case submission_status::exclusively_owned: status = hal::CONTROL_RESOURCE_BUSY; break;
        default: status = hal::CONTROL_INVALID_STATE; break;
        }
    } else if (op != 11 && op != kRecordingStatus) {
        static constexpr app_gimbal_operation operations[] = {
            app_gimbal_operation::stop, app_gimbal_operation::initialize, app_gimbal_operation::release,
            app_gimbal_operation::enable, app_gimbal_operation::disable, app_gimbal_operation::recenter,
            app_gimbal_operation::stop, app_gimbal_operation::refresh, app_gimbal_operation::acquire,
            app_gimbal_operation::input, app_gimbal_operation::relinquish,
            app_gimbal_operation::stop, // opcode11为缓存查询，不进入命令提交分支。
            app_gimbal_operation::turn_back};
        command.operation = operations[op]; command.token = control_token;
        if (op == 9) {
            const auto signed_axis = [](const std::uint8_t* p) {
                const auto v = int(read_le(p, 2)); return v >= 32768 ? v - 65536 : v;
            };
            const int yaw = signed_axis(data + 20), pitch = signed_axis(data + 22), roll = signed_axis(data + 24);
            const auto speed = read_le(data + 26, 2);
            if (yaw < -1000 || yaw > 1000 || pitch < -1000 || pitch > 1000 || roll < -1000 || roll > 1000 || speed > 1000 || !control_token || control_sequence == UINT64_MAX) {
                status = hal::CONTROL_INVALID_ARGUMENT;
            } else {
                command.yaw = yaw / 1000.f; command.pitch = pitch / 1000.f; command.roll = roll / 1000.f;
                command.speed = speed / 1000.f; command.sequence = ++control_sequence;
            }
        }
        if ((op == 10 || op == 9) && !control_token) { status = hal::CONTROL_INVALID_STATE; }
        if (status == 0) {
            const auto reply = app.submit(command); status = reply.status; id = reply.id;
            if (op == 8 && status == 0) { control_token = reply.token; control_sequence = 0; }
            if (status == 0 && (op == 10 || (op >= 1 && op <= 7) || op == kTurnBackOperation)) { control_token = 0; }
        }
    }
    const auto state = app.query_gimbal_status();
    const auto camera = app.query_camera_status();
    const bool recording_operation = op >= kStartRecording;
    std::uint64_t completed_recording = 0;
    int recording_result = hal::CONTROL_WOULD_BLOCK;
    if (recording_request_id) {
        const auto result = app.query_camera_command_result(recording_request_id);
        if (!result) { recording_result = hal::CONTROL_INVALID_STATE; completed_recording = recording_request_id; }
        else if (result->state == request_state::completed || result->state == request_state::cancelled) {
            completed_recording = recording_request_id;
            recording_result = result->camera_status.value_or(hal::CONTROL_INVALID_STATE);
        }
    }
    if (op == kRecordingStatus) { id = recording_request_id; }
    last_control_reply = {};
    auto* reply = last_control_reply.data();
    std::memcpy(reply, "SVC1", 4); reply[4] = op;
    write_le(reply + 8, control_session, 8); write_le(reply + 16, request, 4);
    write_le(reply + 20, std::uint32_t(status), 4); write_le(reply + 24, id, 8);
    write_le(reply + 32, recording_operation ? completed_recording : state.completed_id, 8);
    write_le(reply + 40, std::uint32_t(recording_operation ? recording_result : state.completed_status), 4);
    const unsigned flags = unsigned(state.supported) | (unsigned(state.device.initialized) << 1) |
        (unsigned(state.device.motors_enabled) << 2) | (unsigned(state.busy) << 3) |
        (unsigned(state.device.link_fault) << 4) | (unsigned(state.stop_unconfirmed) << 5) |
        (unsigned(state.device.motors_known) << 6) |
        (unsigned(state.capabilities.turn_back) << kTurnBackCapabilityBit) |
        (unsigned(camera.camera.board_recording_supported) << kRecordingSupportedBit) |
        (unsigned(camera.camera.board_recording.active) << kRecordingActiveBit) |
        (unsigned(camera.camera.uvc_running && camera.camera.uvc && camera.camera.uvc->codec == hal::video_codec::H264) << kH264StreamingBit);
    write_le(reply + 44, flags, 4);
    // 新增尾部字段；旧客户端忽略。13..15的id/completed仅属于相机队列。
    write_le(reply + 48, static_cast<unsigned>(camera.camera.board_recording.state), 4);
    write_le(reply + 52, std::uint32_t(camera.camera.board_recording.error), 4);
    write_le(reply + 56, std::min<std::uint64_t>(camera.camera.board_recording.video_frames, UINT32_MAX), 4);
    write_le(reply + 60, std::min<std::uint64_t>(camera.camera.board_recording.audio_frames, UINT32_MAX), 4);
    if (op != 9 && op != 11 && op != kRecordingStatus) { SV_LOG_INFO("uvc.control", "XU op=%u request=%u accepted_status=%d id=%llu", op, request, status, (unsigned long long)id); }
    return 0; // USB传输成功；业务接收/执行结果在回复中独立表示。
}
}

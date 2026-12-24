#include "camera_controller.h"
#include "camera_availability.h"
#include <limits>
#include <utility>

namespace sx_app {
namespace {
bool valid_operation(camera_operation operation)
{
    switch (operation) {
    case camera_operation::start_board_recording:
    case camera_operation::stop_board_recording:
    case camera_operation::query_board_recording:
    case camera_operation::query_exposure:
    case camera_operation::set_auto_exposure:
    case camera_operation::set_exposure_time:
    case camera_operation::test_portrait:
    case camera_operation::test_landscape:
    case camera_operation::test_orientation_release:
    case camera_operation::request_uvc_keyframe:
    case camera_operation::start_uvc:
    case camera_operation::stop_uvc:
    case camera_operation::prepare_preview:
    case camera_operation::start_preview:
    case camera_operation::stop_preview:
    case camera_operation::release_preview:
    case camera_operation::prepare_recording:
    case camera_operation::start_recording:
    case camera_operation::stop_recording:
    case camera_operation::release_recording:
    case camera_operation::retry_reconfiguration:
    case camera_operation::query_recording_capabilities: return true;
    }
    return false;
}
}

camera_controller::camera_controller(video_coordinator& coordinator, hal::orientation_test_control* orientation)
    : m_camera(coordinator.cameraService()), m_video(coordinator), m_orientation(orientation), m_owner(std::this_thread::get_id())
{
    publish_state();
}

camera_controller::~camera_controller()
{
    close();
    // 正常路径由测试cleanup先归还方向；析构在控制线程尽力兜底。
    if (m_orientation) { m_orientation->set_test_enabled(false); }
}

submission camera_controller::submit(const camera_command& command)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (command.operation == camera_operation::test_portrait || command.operation == camera_operation::test_landscape ||
        command.operation == camera_operation::test_orientation_release) { return {submission_status::invalid_command, 0}; }
    if (m_snapshot.camera.test_rotation &&
        (command.operation == camera_operation::start_uvc ||
         command.operation == camera_operation::prepare_preview || command.operation == camera_operation::prepare_recording ||
         command.operation == camera_operation::start_preview || command.operation == camera_operation::start_recording)) {
        return {submission_status::exclusively_owned, 0}; // 先清理仍使用模拟源的残留资源。
    }
    if (m_session_token) { return {submission_status::exclusively_owned, 0}; }
    return enqueue(command);
}

std::optional<std::uint64_t> camera_controller::acquire_session()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto& c = m_snapshot.camera;
    if (!m_snapshot.accepting || m_session_token || !m_next_session_token || m_count ||
        m_snapshot.active_request || m_snapshot.polling_rotation || m_snapshot.state_query_status != 0 ||
        c.recording_running || c.recording_runtime_active || c.uvc_resources_present || c.uvc_restore_pending || c.preview_cleanup_required ||
        c.recording_cleanup_required || c.source_restore_pending || c.preview_preparation_restore_pending ||
        c.reconfiguration_status != 0 || c.automatic_reconfiguration_status != 0) { return std::nullopt; }
    m_session_token = m_next_session_token;
    m_next_session_token = m_session_token == std::numeric_limits<std::uint64_t>::max() ? 0 : m_session_token + 1;
    m_snapshot.exclusively_owned = true;
    return m_session_token;
}

submission camera_controller::submit_session(std::uint64_t token, const camera_command& command)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!token || token != m_session_token) { return {submission_status::exclusively_owned, 0}; }
    return enqueue(command);
}

bool camera_controller::release_session(std::uint64_t token)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!token || token != m_session_token || m_count || m_snapshot.active_request) { return false; }
    m_session_token = 0;
    m_snapshot.exclusively_owned = false;
    return true;
}

submission camera_controller::enqueue(const camera_command& command)
{
    if (!m_snapshot.accepting) { return {submission_status::closed, 0}; }
    if (!valid_operation(command.operation)) { return {submission_status::invalid_command, 0}; }
    if (m_count == m_queue.size()) { return {submission_status::queue_full, 0}; }
    if (m_next_id == 0) { return {submission_status::id_exhausted, 0}; }
    for (std::size_t offset = 0; offset < m_records.size(); ++offset) {
        const auto slot = (m_next_slot + offset) % m_records.size();
        auto& entry = m_records[slot];
        if (entry.result.id != 0 && (entry.result.state == request_state::queued ||
                                     entry.result.state == request_state::executing)) { continue; }
        const auto id = m_next_id;
        entry.command = command;
        entry.result = {id, command.operation, request_state::queued, std::nullopt};
        m_queue[(m_head + m_count) % m_queue.size()] = slot;
        ++m_count;
        m_next_slot = (slot + 1) % m_records.size();
        m_next_id = id == std::numeric_limits<std::uint64_t>::max() ? 0 : id + 1;
        m_snapshot.pending_requests = m_count;
        return {submission_status::accepted, id};
    }
    return {submission_status::queue_full, 0};
}

std::optional<camera_result> camera_controller::query(std::uint64_t id) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (id == 0) { return std::nullopt; }
    for (const auto& entry : m_records) {
        if (entry.result.id == id) { return entry.result; }
    }
    return std::nullopt;
}

camera_control_snapshot camera_controller::query_status() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    auto value = m_snapshot;
    value.operations = camera_availability(value);
    if (!value.exclusively_owned && value.camera.test_rotation) {
        for (auto& item : value.operations) {
            if (item.operation == camera_operation::prepare_preview || item.operation == camera_operation::prepare_recording ||
                item.operation == camera_operation::start_preview || item.operation == camera_operation::start_recording) {
                item.enabled = false; item.reason = availability_reason::recovery_required;
            }
        }
    }
    return value;
}

int camera_controller::release_test_orientation()
{
    const auto state = m_video.getStatus();
    if (state.uvc_resources_present || state.uvc_restore_pending || state.recording_running || state.recording_runtime_active || state.preview_running || state.preview_runtime_active ||
        state.preview_resources_present || state.recording_resources_present || state.source_restore_pending ||
        state.preview_preparation_restore_pending || state.reconfiguration_status != 0) { return hal::CONTROL_WOULD_BLOCK; }
    const int status = m_orientation ? m_orientation->set_test_enabled(false) : hal::CONTROL_OK;
    if (status == 0) { m_test_rotation.reset(); }
    return status;
}

int camera_controller::apply_test_rotation(hal::display_rotation rotation)
{
    if (!m_orientation) { return hal::CONTROL_UNSUPPORTED; }
    const auto before = m_video.getStatus();
    if (before.uvc_resources_present || before.uvc_restore_pending || before.recording_running || before.recording_runtime_active) { return hal::CONTROL_WOULD_BLOCK; }
    int status = m_orientation->set_test_enabled(true);
    if (status == 0) { status = m_orientation->set_test_rotation(rotation); }
    if (status != 0) {
        m_orientation->set_test_enabled(false);
        m_test_rotation.reset();
        return status;
    }
    m_test_rotation = rotation;
    // 未准备预览时只改变来源；后续prepare会直接读取新方向。
    return before.preview_prepared ? m_video.pollDisplayRotation() : hal::CONTROL_OK;
}

int camera_controller::execute(const camera_command& command, std::optional<recording_capabilities>& capabilities, std::optional<hal::exposure_status>& exposure)
{
    switch (command.operation) {
    case camera_operation::start_board_recording: return m_video.startBoardRecording();
    case camera_operation::stop_board_recording: return m_video.stopBoardRecording();
    case camera_operation::query_board_recording: return m_video.refreshBoardRecording();
    case camera_operation::set_auto_exposure: return m_camera.setAutoExposure(command.auto_exposure);
    case camera_operation::set_exposure_time: return m_camera.setExposureTime(command.exposure_us);
    case camera_operation::query_exposure: {
        hal::exposure_status value;
        const int status = m_camera.queryExposure(value);
        if (status == 0) { exposure = value; }
        return status;
    }
    case camera_operation::test_portrait: return apply_test_rotation(hal::display_rotation::ROTATION_0);
    case camera_operation::test_landscape: return apply_test_rotation(hal::display_rotation::ROTATION_90);
    case camera_operation::test_orientation_release: return release_test_orientation();
    case camera_operation::request_uvc_keyframe: return m_video.uvcService().requestKeyframe();
    case camera_operation::start_uvc: return m_video.startUvc(command.uvc);
    case camera_operation::stop_uvc: return m_video.stopUvc();
    case camera_operation::prepare_preview: return m_video.preparePreview();
    case camera_operation::start_preview: return m_video.startPreview();
    case camera_operation::stop_preview: return m_video.stopPreview();
    case camera_operation::release_preview: return m_video.releasePreview();
    case camera_operation::prepare_recording: return m_video.prepareRecording(command.recording);
    case camera_operation::start_recording: return m_video.startRecording();
    case camera_operation::stop_recording: return m_video.stopRecording();
    case camera_operation::release_recording: return m_video.releaseRecording();
    case camera_operation::retry_reconfiguration: return m_video.retryPreviewReconfiguration();
    case camera_operation::query_recording_capabilities: {
        recording_capabilities value;
        const int status = m_camera.queryRecordingCapabilities(command.capability_query, value);
        if (status == hal::CONTROL_OK) { capabilities = std::move(value); }
        return status;
    }
    }
    return hal::CONTROL_INVALID_ARGUMENT;
}

void camera_controller::publish_state()
{
    camera_status state;
    int status = hal::CONTROL_OK;
    try {
        state = m_video.getStatus();
        state.orientation_test_supported = m_orientation != nullptr;
        state.test_rotation = m_test_rotation;
    }
    catch (...) { status = hal::CONTROL_INVALID_STATE; }
    std::lock_guard<std::mutex> lock(m_mutex);
    if (status == hal::CONTROL_OK) { m_snapshot.camera = state; }
    m_snapshot.state_query_status = status;
    ++m_snapshot.revision;
    return;
}

bool camera_controller::process_one()
{
    if (std::this_thread::get_id() != m_owner) { return false; }
    std::size_t slot;
    camera_command command;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_snapshot.accepting || !m_count || m_snapshot.active_request || m_snapshot.polling_rotation) { return false; }
        slot = m_queue[m_head];
        m_head = (m_head + 1) % m_queue.size();
        --m_count;
        command = m_records[slot].command;
        m_records[slot].result.state = request_state::executing;
        m_snapshot.active_request = m_records[slot].result.id;
        m_snapshot.pending_requests = m_count;
    }
    int status;
    std::optional<recording_capabilities> capabilities;
    std::optional<hal::exposure_status> exposure;
    try { status = execute(command, capabilities, exposure); }
    catch (...) { status = hal::CONTROL_INVALID_STATE; }
    publish_state();
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_records[slot].result.exposure = exposure;
        m_records[slot].result.capabilities = std::move(capabilities);
        m_records[slot].result.camera_status = status;
        m_records[slot].result.state = request_state::completed;
        m_snapshot.active_request = 0;
    }
    return true;
}

void camera_controller::poll_display_rotation()
{
    if (std::this_thread::get_id() != m_owner) { return; }
    bool retry_state_query;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_snapshot.accepting || m_session_token || m_snapshot.active_request || m_snapshot.polling_rotation) { return; }
        retry_state_query = m_snapshot.state_query_status != hal::CONTROL_OK;
    }
    if (retry_state_query) { publish_state(); }
    try { m_video.refreshBoardRecording(); } catch (...) { /* 下次轮询/stop继续处理清理。 */ }
    publish_state();
    // 失败测试已归还会话时，普通释放操作完成全部残留清理后再关闭模拟。
    if (m_test_rotation) {
        if (release_test_orientation() == hal::CONTROL_OK) { publish_state(); }
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_snapshot.accepting || m_session_token || m_snapshot.active_request || m_snapshot.polling_rotation ||
            !m_snapshot.camera.preview_prepared) { return; }
        m_snapshot.polling_rotation = true;
    }
    int status;
    try { status = m_video.pollDisplayRotation(); }
    catch (...) { status = hal::CONTROL_INVALID_STATE; }
    publish_state();
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_snapshot.rotation_poll_status = status;
        m_snapshot.polling_rotation = false;
    }
    return;
}

void camera_controller::close()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_snapshot.accepting = false;
    while (m_count) {
        m_records[m_queue[m_head]].result.state = request_state::cancelled;
        m_head = (m_head + 1) % m_queue.size();
        --m_count;
    }
    m_snapshot.pending_requests = 0;
    return;
}
}

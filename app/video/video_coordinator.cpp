#include "video_coordinator.h"
#include "app/camera/camera_service.h"
#include "hal/hal_node_factory.h"
#include "utils/logging.h"
#include <utility>
namespace sx_app {
namespace {
constexpr hal::node_id kSourceId = hal::kDefaultNodeId;
constexpr hal::node_id kUvcSclId = 1;
constexpr std::uint32_t kUvcSclPort = 0;
constexpr const char* kUvcFeature = "uvc";
bool validUvcConfig(const hal::uvc_stream_config& config)
{
    return (config.codec == hal::video_codec::H264 || config.codec == hal::video_codec::MJPEG) &&
        config.width && config.height && config.fps_num && config.fps_den;
}
}
video_coordinator::video_coordinator(camera_service& camera, uvc_service& uvc, hal::pipeline& pipeline, board_recording_service* recording)
    : m_camera(camera), m_pipeline(&pipeline), m_uvc(uvc), m_board_recording(recording) {}
video_coordinator::~video_coordinator()
{
    try {
        if (deinit() != hal::CONTROL_OK) { SV_LOG_ERROR("camera.uvc", "Video coordinator destructor cleanup failed"); }
    } catch (...) { SV_LOG_ERROR("camera.uvc", "Video coordinator destructor cleanup exception"); }
}
bool video_coordinator::ownsUvcResources() const
{
    return m_uvc.streamSelected() || m_uvc_preparation_snapshot || m_uvc_preview_restore_pending ||
        m_pipeline->get_feature_status(kUvcFeature).exists;
}
bool video_coordinator::uvcRecoveryPending() const
{
    return bool(m_uvc_preparation_snapshot) || m_uvc_preview_restore_pending;
}
void video_coordinator::appendUvcStatus(camera_status& result) const
{
    const auto stream = m_uvc.streamStatus();
    result.uvc_restore_pending = uvcRecoveryPending();
    result.uvc = stream.config;
    result.uvc_stream_resources_ready = stream.resources_ready;
    result.uvc_running = stream.running;
    result.uvc_resources_present = stream.resources_present;
    result.uvc_runtime_active = stream.runtime_active;
    result.uvc_cleanup_status = stream.cleanup_status;
    result.uvc_cleanup_required = stream.cleanup_required;
    return;
}

int video_coordinator::prepareUvcStream(const hal::uvc_stream_config& config)
{
    if (!validUvcConfig(config)) { return hal::CONTROL_INVALID_ARGUMENT; }
    if (m_uvc_preparation_snapshot || m_uvc_preview_restore_pending) { return hal::CONTROL_INVALID_STATE; }
    if (m_uvc.streamSelected()) {
        return !m_uvc.streamFailed() && m_pipeline && m_pipeline->get_feature_status(kUvcFeature).prepared &&
            !m_pipeline->get_feature_status(kUvcFeature).runtime_failed && same_uvc_config(config, m_uvc.streamConfig()) ? hal::CONTROL_OK : hal::CONTROL_INVALID_STATE;
    }
    const auto state = getStatus();
    if (state.recording_running || state.recording_runtime_active) { return hal::CONTROL_RESOURCE_BUSY; }
    if (state.recording_cleanup_required || state.preview_cleanup_required || state.uvc_resources_present ||
        state.source_restore_pending || state.preview_preparation_restore_pending ||
        state.reconfiguration_status != hal::CONTROL_OK || state.automatic_reconfiguration_status != hal::CONTROL_OK) {
        return hal::CONTROL_INVALID_STATE;
    }
    int status = m_pipeline->is_initialized() ? hal::CONTROL_OK : hal::CONTROL_INVALID_STATE;
    if (status != hal::CONTROL_OK) { return status; }
    hal::uvc_stream_preparation preparation;
    status = m_uvc.resolveStream(config, preparation);
    if (status != hal::CONTROL_OK) { return status; }
    const auto target = preparation.source();
    uvc_preparation_snapshot snapshot;
    snapshot.had_recording = m_camera.videoState().recording_prepared;
    snapshot.recording = m_camera.videoState().recording;
    snapshot.request = m_camera.videoState().request;
    snapshot.preview = m_camera.videoState().preview;
    if (snapshot.had_recording) {
        const auto scl = std::dynamic_pointer_cast<hal::hal_scl>(
            m_pipeline->get_node(hal::HW_TYPE_SCL, kUvcSclId));
        hal::scl_output_config output;
        if (!scl) { return hal::CONTROL_INVALID_STATE; }
        status = scl->get_output_config(kUvcSclPort, output);
        if (status != hal::CONTROL_OK) { return status; }
        snapshot.recording_output = output;
    }
    const auto sensor = std::dynamic_pointer_cast<hal::hal_sensor>(m_pipeline->get_node(hal::HW_TYPE_SENSOR, kSourceId));
    if (sensor) {
        hal::sensor_mode previous;
        status = sensor->get_mode(previous);
        if (status != hal::CONTROL_OK) { return status; }
        snapshot.mode = previous;
    }
    m_uvc_preparation_snapshot = snapshot;
    m_uvc.selectStream(config);
    try {
        if (snapshot.had_recording) {
            status = releaseRecording();
            if (status == hal::CONTROL_OK) { m_uvc_preparation_snapshot->recording_released = true; }
        }
        if (status == hal::CONTROL_OK && m_camera.videoState().preview_prepared && snapshot.mode) {
            auto output = m_camera.videoState().preview;
            const int geometry = m_camera.previewOutputForSource(target, output);
            if (geometry != hal::CONTROL_OK && geometry != hal::CONTROL_UNSUPPORTED) { status = geometry; }
            if (status == hal::CONTROL_OK) {
                m_uvc_preparation_snapshot->source_changed = true;
                status = m_camera.reconfigurePreview(output, target);
            }
        }
        if (status == hal::CONTROL_OK) {
            status = m_uvc.prepareStream(std::move(preparation));
        }
    } catch (...) { status = hal::CONTROL_INVALID_STATE; }
    if (status != hal::CONTROL_OK) {
        const int recovered = restoreUvcPreparation();
        SV_LOG_ERROR("camera.uvc", "UVC prepare failed: status=%d recovery=%d", status, recovered);
        return status;
    }
    // 视频尚未启动，回退快照保留到start成功，失败仍恢复原录像预热。
    return hal::CONTROL_OK;
}

int video_coordinator::restoreUvcPreparation()
{
    if (!m_uvc_preparation_snapshot) { return hal::CONTROL_OK; }
    if (!m_pipeline) { return hal::CONTROL_INVALID_STATE; }
    try {
        int status = m_pipeline->retry_reconfiguration();
        if (status != 0) { return status; }
        status = m_uvc.releaseStreamResources();
        if (status != 0) { return status; }
        auto& snapshot = *m_uvc_preparation_snapshot;
        // releaseRecording可能部分失败，先完成旧申请的撤回，不能叠加一次prepare。
        if (snapshot.had_recording && !snapshot.recording_released) {
            status = releaseRecording();
            if (status != 0) { return status; }
            snapshot.recording_released = true;
        }
        if (snapshot.source_changed && snapshot.mode && m_camera.videoState().preview_prepared) {
            status = m_camera.reconfigurePreview(snapshot.preview, *snapshot.mode);
            if (status != 0) { return status; }
            snapshot.source_changed = false;
        }
        if (snapshot.had_recording && snapshot.recording_released) {
            const hal::sensor_mode* mode = snapshot.mode ? &*snapshot.mode : nullptr;
            status = m_camera.restoreRecordingResources(snapshot.recording, mode);
            if (status != 0) {
                // 部分回退申请也要保留，下一次恢复先release再重新申请。
                snapshot.recording_released = !m_pipeline->get_feature_status("recording").exists;
                return status;
            }
            if (snapshot.recording_output && snapshot.mode) {
                status = m_camera.restoreRecordingOutput(*snapshot.mode, snapshot.recording, *snapshot.recording_output);
                if (status != hal::CONTROL_OK) { snapshot.recording_released = false; return status; }
            }
            m_camera.completeRecordingRestore(snapshot.request);
        }
        m_uvc.completeStreamRelease();
        m_camera.resumeAutomaticPreview();
        m_uvc_preparation_snapshot.reset();
        return hal::CONTROL_OK;
    } catch (...) { return hal::CONTROL_INVALID_STATE; }
}

int video_coordinator::startUvcStream()
{
    if (m_uvc_preview_restore_pending) { return hal::CONTROL_INVALID_STATE; }
    return m_uvc.startStream();
}

int video_coordinator::requestUvcKeyframe()
{
    return m_uvc.requestKeyframe();
}

int video_coordinator::startUvc(const hal::uvc_stream_config& config)
{
    if (m_pipeline && m_pipeline->get_feature_status(kUvcFeature).running) {
        return same_uvc_config(config, m_uvc.streamConfig()) ? hal::CONTROL_OK : hal::CONTROL_RESOURCE_BUSY;
    }
    const int prepared = prepareUvcStream(config);
    if (prepared != hal::CONTROL_OK) { return prepared; }
    const int status = startUvcStream();
    if (status != hal::CONTROL_OK) {
        const int cleanup = restoreUvcPreparation();
        SV_LOG_ERROR("camera.uvc", "UVC start failed: status=%d recovery=%d", status, cleanup);
    } else {
        m_uvc_preview_baseline = *m_uvc_preparation_snapshot;
        m_uvc_preparation_snapshot.reset();
    }
    return status;
}

int video_coordinator::stopUvc()
{
    // 停止的是本次视频链路；不关闭USB设备服务或注销平台回调。
    return releaseUvcStream();
}

int video_coordinator::restoreUvcPreview()
{
    if (!m_uvc_preview_restore_pending) { return hal::CONTROL_OK; }
    if (!m_camera.videoState().preview_prepared) {
        m_uvc_preview_restore_pending = false; m_uvc_preview_baseline.reset();
        return hal::CONTROL_OK;
    }
    // 显式恢复先完成pipeline回退，再解除自动重配的旧错误屏障。
    const int recovered = m_pipeline->retry_reconfiguration();
    if (recovered != hal::CONTROL_OK) { return recovered; }
    m_camera.resumeAutomaticPreview();
    // 暂时解除本恢复标志，允许普通方向轮询；出错/异常则恢复屏障。
    m_uvc_preview_restore_pending = false;
    int status = hal::CONTROL_INVALID_STATE;
    try { status = pollDisplayRotation(); } catch (...) { status = hal::CONTROL_INVALID_STATE; }
    const auto display = std::dynamic_pointer_cast<hal::hal_display>(
        m_pipeline->get_node(hal::HW_TYPE_LINUX_FB, hal::kDefaultNodeId));
    hal::display_size area;
    const bool needs_baseline = status == hal::CONTROL_UNSUPPORTED ||
        (display && display->get_recommended_input_size(area) == hal::CONTROL_UNSUPPORTED);
    if (needs_baseline && m_uvc_preview_baseline && m_uvc_preview_baseline->mode) {
        status = m_camera.reconfigurePreview(m_uvc_preview_baseline->preview, *m_uvc_preview_baseline->mode);
    }
    if (status != 0) { m_uvc_preview_restore_pending = true; }
    else { m_uvc_preview_baseline.reset(); }
    return status;
}

int video_coordinator::releaseUvcStream()
{
    // 必须先排空/关闭MP4，再释放UVC编码和源；文件失败不阻止安全撤回。
    if (m_board_recording) { const int closed = m_board_recording->release(); if (closed) { return closed; } }
    if (m_uvc_preparation_snapshot) { return restoreUvcPreparation(); }
    if (!m_pipeline) { return hal::CONTROL_OK; }
    int status = m_pipeline->retry_reconfiguration();
    if (status != 0) { return status; }
    const bool existed = m_pipeline->get_feature_status(kUvcFeature).exists;
    status = m_uvc.releaseStreamResources();
    if (status != 0) { return status; }
    m_uvc.completeStreamRelease();
    if (existed) { m_uvc_preview_restore_pending = true; }
    return restoreUvcPreview();
}
camera_status video_coordinator::getStatus() const
{
    auto result = m_camera.getStatus();
    appendUvcStatus(result);
    result.board_recording_supported = m_board_recording != nullptr;
    if (m_board_recording) { result.board_recording = m_board_recording->status(); }
    return result;
}
int video_coordinator::startBoardRecording()
{
    if (!m_board_recording) { return hal::CONTROL_UNSUPPORTED; }
    const auto stream = m_uvc.streamStatus();
    if (!stream.running || uvcRecoveryPending() || !stream.config) { return hal::CONTROL_INVALID_STATE; }
    if (stream.config->codec != hal::video_codec::H264) { return hal::CONTROL_UNSUPPORTED; }
    return m_board_recording->start();
}
int video_coordinator::stopBoardRecording()
{ return m_board_recording ? m_board_recording->stop() : hal::CONTROL_UNSUPPORTED; }
int video_coordinator::refreshBoardRecording()
{
    if (!m_board_recording) { return hal::CONTROL_UNSUPPORTED; }
    const auto state = m_board_recording->status();
    if (state.state == hal::av_recording_state::failed && m_board_recording->resources_present()) {
        return m_board_recording->release();
    }
    return hal::CONTROL_OK;
}
int video_coordinator::init() { return preparePreview(); }
int video_coordinator::start() { return startPreview(); }
int video_coordinator::preparePreview()
{
    if (uvcRecoveryPending()) { return hal::CONTROL_INVALID_STATE; }
    return m_camera.preparePreview(ownsUvcResources());
}
int video_coordinator::startPreview()
{
    if (uvcRecoveryPending()) { return hal::CONTROL_INVALID_STATE; }
    return m_camera.startPreview();
}
int video_coordinator::stopPreview() { return m_camera.stopPreview(); }
int video_coordinator::releasePreview()
{
    if (uvcRecoveryPending()) { return hal::CONTROL_INVALID_STATE; }
    return m_camera.releasePreview();
}
int video_coordinator::pollDisplayRotation()
{
    if (uvcRecoveryPending()) { return hal::CONTROL_INVALID_STATE; }
    return m_camera.pollDisplayRotation(ownsUvcResources());
}
int video_coordinator::retryPreviewReconfiguration()
{
    if (uvcRecoveryPending()) { return releaseUvcStream(); }
    if (ownsUvcResources()) { return hal::CONTROL_WOULD_BLOCK; }
    return m_camera.retryPreviewReconfiguration();
}
int video_coordinator::prepareRecording(const recording_config& config)
{
    if (ownsUvcResources()) { return hal::CONTROL_RESOURCE_BUSY; }
    return m_camera.prepareRecording(config);
}
int video_coordinator::prepareRecording(const recording_request& request)
{
    if (ownsUvcResources()) { return hal::CONTROL_RESOURCE_BUSY; }
    return m_camera.prepareRecording(request);
}
int video_coordinator::startRecording()
{
    if (ownsUvcResources()) { return hal::CONTROL_RESOURCE_BUSY; }
    return m_camera.startRecording();
}
int video_coordinator::stopRecording() { return m_camera.stopRecording(); }
int video_coordinator::releaseRecording()
{
    const int restored = m_camera.restorePreviewPreparation();
    if (restored != hal::CONTROL_OK) { return restored; }
    if (m_pipeline->reconfiguration_status() != hal::CONTROL_OK) {
        const int recovered = retryPreviewReconfiguration();
        if (recovered != hal::CONTROL_OK) { return recovered; }
    }
    return m_camera.releaseRecording();
}
int video_coordinator::getRecordingSelection(resolved_recording_config& selected) const
{ return m_camera.getRecordingSelection(selected); }
int video_coordinator::queryRecordingCapabilities(const recording_capability_query& query, recording_capabilities& capabilities) const
{ return m_camera.queryRecordingCapabilities(query, capabilities); }
int video_coordinator::stop()
{
    const int restored = m_camera.restorePreviewPreparation();
    if (restored != hal::CONTROL_OK) { return restored; }
    if (m_pipeline->reconfiguration_status() != hal::CONTROL_OK) {
        const int recovered = retryPreviewReconfiguration();
        if (recovered != hal::CONTROL_OK) { return recovered; }
    }
    const int uvc = stopUvc();
    const int recording = stopRecording();
    const int preview = stopPreview();
    return uvc != hal::CONTROL_OK ? uvc : recording != hal::CONTROL_OK ? recording : preview;
}
int video_coordinator::deinit()
{
    const int stopped = stop();
    if (stopped != hal::CONTROL_OK) { return stopped; }
    const int uvc = releaseUvcStream();
    if (uvc != hal::CONTROL_OK) { return uvc; }
    const int recording = releaseRecording();
    const int preview = releasePreview();
    return recording != hal::CONTROL_OK ? recording : preview;
}

}

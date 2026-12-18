#include "camera.h"
#include "hal/hal_node_factory.h"
#include "hal/hal_uvc.h"
#include "sensor_mode_selection.h"
#include "utils/logging.h"
#include <algorithm>

namespace sx_app {
namespace {
constexpr hal::node_id kSourceId = hal::kDefaultNodeId;
constexpr hal::node_id kUvcSclId = 1;
constexpr hal::node_id kUvcEncoderId = hal::kDefaultNodeId;
constexpr hal::node_id kUvcSinkId = hal::kDefaultNodeId;
constexpr hal::node_id kPreviewSclId = 0;
constexpr std::uint32_t kUvcIspPort = 1;
constexpr std::uint32_t kUvcSclPort = 0;
constexpr const char* kUvcFeature = "uvc";

bool validUvcConfig(const hal::uvc_stream_config& config)
{
    return (config.codec == hal::video_codec::H264 || config.codec == hal::video_codec::MJPEG) &&
        config.width && config.height && config.fps_num && config.fps_den;
}
}

bool camera::uvcOwnsResources() const
{
    return m_uvc_stream_resources_ready || m_uvc_preparation_snapshot || m_uvc_preview_restore_pending ||
        (m_pipeline && m_pipeline->get_feature_status(kUvcFeature).exists);
}

int camera::selectUvcConfiguration(const hal::uvc_stream_config& config,
                                    hal::sensor_mode& selected, hal::venc_config& encoder) const
{
    if (!validUvcConfig(config)) { return hal::CONTROL_INVALID_ARGUMENT; }
    // 创建/校验输出端在释放录像之前完成；不支持的平台无副作用拒绝。
    const auto sink = m_factory.create_hal_adaptor(hal::HW_TYPE_UVC_SINK, kUvcSinkId);
    if (sink.status != hal::CONTROL_OK) { return sink.status; }
    const auto output = std::dynamic_pointer_cast<hal::hal_uvc_sink>(sink.value);
    if (!output) { return hal::CONTROL_UNSUPPORTED; }
    int status = output->set_config(config);
    if (status != hal::CONTROL_OK) { return status; }
    const auto created = m_factory.create_hal_adaptor(hal::HW_TYPE_VENC, kUvcEncoderId);
    if (created.status != hal::CONTROL_OK) { return created.status; }
    const auto venc = std::dynamic_pointer_cast<hal::hal_venc>(created.value);
    if (!venc) { return hal::CONTROL_UNSUPPORTED; }
    std::vector<hal::venc_profile> profiles;
    status = venc->get_supported_profiles(profiles);
    if (status != hal::CONTROL_OK) { return status; }
    const hal::venc_profile* profile = nullptr;
    for (const auto& item : profiles) {
        if (item.codec == config.codec && item.width == config.width && item.height == config.height &&
            item.fps_num && item.fps_den && item.recommended_bitrate_bps &&
            std::uint64_t(item.fps_num) * config.fps_den == std::uint64_t(config.fps_num) * item.fps_den) {
            profile = &item; break;
        }
    }
    if (!profile) { return hal::CONTROL_UNSUPPORTED; }
    encoder = {config.codec, config.width, config.height, config.fps_num, config.fps_den,
        hal::rate_control_mode::CBR, profile->recommended_bitrate_bps,
        config.codec == hal::video_codec::H264 ? config.fps_num / config.fps_den : 0};
    status = venc->set_config(encoder);
    if (status != hal::CONTROL_OK) { return status; }
    auto sensor = m_pipeline ? std::dynamic_pointer_cast<hal::hal_sensor>(
        m_pipeline->get_node(hal::HW_TYPE_SENSOR, kSourceId)) : nullptr;
    if (!sensor) {
        const auto source = m_factory.create_hal_adaptor(hal::HW_TYPE_SENSOR, kSourceId);
        if (source.status != hal::CONTROL_OK) { return source.status; }
        sensor = std::dynamic_pointer_cast<hal::hal_sensor>(source.value);
    }
    if (!sensor) { return hal::CONTROL_UNSUPPORTED; }
    std::vector<hal::sensor_mode> modes;
    status = sensor->get_supported_modes(modes);
    if (status != hal::CONTROL_OK) { return status; }
    const hal::sensor_mode* best = nullptr;
    for (const auto& mode : modes) {
        if (!mode.fps_num || !mode.fps_den || mode.width < config.width || mode.height < config.height ||
            std::uint64_t(mode.width) * config.height != std::uint64_t(mode.height) * config.width ||
            std::uint64_t(mode.fps_num) * config.fps_den < std::uint64_t(config.fps_num) * mode.fps_den) { continue; }
        if (!best || std::uint64_t(mode.width) * mode.height > std::uint64_t(best->width) * best->height) { best = &mode; }
    }
    if (!best) { return hal::CONTROL_UNSUPPORTED; }
    selected = *best;
    return hal::CONTROL_OK;
}

int camera::prepareUvcStream(const hal::uvc_stream_config& config)
{
    if (!validUvcConfig(config)) { return hal::CONTROL_INVALID_ARGUMENT; }
    if (m_uvc_preparation_snapshot || m_uvc_preview_restore_pending) { return hal::CONTROL_INVALID_STATE; }
    if (m_uvc_stream_resources_ready) {
        return !m_uvc_failed && m_pipeline && m_pipeline->get_feature_status(kUvcFeature).prepared &&
            !m_pipeline->get_feature_status(kUvcFeature).runtime_failed && same_uvc_config(config, m_uvc_config) ? hal::CONTROL_OK : hal::CONTROL_INVALID_STATE;
    }
    const auto state = getStatus();
    if (state.recording_running || state.recording_runtime_active) { return hal::CONTROL_RESOURCE_BUSY; }
    if (state.recording_cleanup_required || state.preview_cleanup_required || state.uvc_resources_present ||
        state.source_restore_pending || state.preview_preparation_restore_pending ||
        state.reconfiguration_status != hal::CONTROL_OK || state.automatic_reconfiguration_status != hal::CONTROL_OK) {
        return hal::CONTROL_INVALID_STATE;
    }
    hal::sensor_mode target;
    hal::venc_config encoder;
    int status = selectUvcConfiguration(config, target, encoder);
    if (status != hal::CONTROL_OK) { return status; }
    status = ensurePipeline();
    if (status != hal::CONTROL_OK) { return status; }
    uvc_preparation_snapshot snapshot;
    snapshot.had_recording = m_recording_prepared;
    snapshot.recording = m_recording_config;
    snapshot.request = m_recording_request;
    snapshot.preview = m_preview_output;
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
    m_uvc_config = config;
    m_uvc_encoder = encoder;
    try {
        if (snapshot.had_recording) {
            status = releaseRecording();
            if (status == hal::CONTROL_OK) { m_uvc_preparation_snapshot->recording_released = true; }
        }
        if (status == hal::CONTROL_OK && m_preview_prepared && snapshot.mode) {
            auto output = m_preview_output;
            const auto display = std::dynamic_pointer_cast<hal::hal_display>(
                m_pipeline->get_node(hal::HW_TYPE_LINUX_FB, hal::kDefaultNodeId));
            if (!display) { status = hal::CONTROL_INVALID_STATE; }
            else {
                const int geometry = buildPreviewOutputConfig(*display, target, output);
                if (geometry != hal::CONTROL_OK && geometry != hal::CONTROL_UNSUPPORTED) { status = geometry; }
            }
            if (status == hal::CONTROL_OK) {
                m_uvc_preparation_snapshot->source_changed = true;
                status = reconfigurePreview(output, target);
            }
        }
        if (status == hal::CONTROL_OK) {
            status = m_pipeline->prepare_feature(kUvcFeature,
                [this, target](hal::pipeline::resource_request& resources) { return prepareUvcResources(resources, target); });
        }
    } catch (...) { status = hal::CONTROL_INVALID_STATE; }
    if (status != hal::CONTROL_OK) {
        const int recovered = restoreUvcPreparation();
        SV_LOG_ERROR("camera.uvc", "UVC prepare failed: status=%d recovery=%d", status, recovered);
        return status;
    }
    // 视频尚未启动，回退快照保留到start成功，失败仍恢复原录像预热。
    m_uvc_stream_resources_ready = true;
    m_uvc_failed = false;
    return hal::CONTROL_OK;
}

hal::node_creation_result camera::createUvcEncoder()
{
    const auto created = m_factory.create_hal_adaptor(hal::HW_TYPE_VENC, kUvcEncoderId);
    if (created.status != hal::CONTROL_OK) { return created; }
    const auto encoder = std::dynamic_pointer_cast<hal::hal_venc>(created.value);
    if (!encoder) { return {hal::CONTROL_UNSUPPORTED, nullptr}; }
    const int status = encoder->set_config(m_uvc_encoder);
    return status == hal::CONTROL_OK ? created : hal::node_creation_result{status, nullptr};
}

hal::node_creation_result camera::createUvcSink()
{
    const auto created = m_factory.create_hal_adaptor(hal::HW_TYPE_UVC_SINK, kUvcSinkId);
    if (created.status != hal::CONTROL_OK) { return created; }
    const auto sink = std::dynamic_pointer_cast<hal::hal_uvc_sink>(created.value);
    if (!sink) { return {hal::CONTROL_UNSUPPORTED, nullptr}; }
    const int status = sink->set_config(m_uvc_config);
    return status == hal::CONTROL_OK ? created : hal::node_creation_result{status, nullptr};
}

std::int8_t camera::prepareUvcResources(hal::pipeline::resource_request& resources,
                                       const hal::sensor_mode& target)
{
    auto status = acquireCameraSensor(resources, target);
    if (status != 0) { return status; }
    status = acquireCameraNode(resources, hal::HW_TYPE_ISP, kSourceId);
    if (status != 0) { return status; }
    status = resources.connect(hal::HW_TYPE_SENSOR, kSourceId, 0, hal::HW_TYPE_ISP, kSourceId, 0);
    if (status != 0) { return status; }
    status = acquireCameraNode(resources, hal::HW_TYPE_SCL, kUvcSclId);
    if (status != 0) { return status; }
    status = resources.connect(hal::HW_TYPE_ISP, kSourceId, kUvcIspPort, hal::HW_TYPE_SCL, kUvcSclId, 0);
    if (status != 0) { return status; }
    const auto scl = std::dynamic_pointer_cast<hal::hal_scl>(m_pipeline->get_node(hal::HW_TYPE_SCL, kUvcSclId));
    if (!scl) { return hal::CONTROL_UNSUPPORTED; }
    hal::scl_output_config previous;
    status = static_cast<std::int8_t>(scl->get_output_config(kUvcSclPort, previous));
    if (status != 0) { return status; }
    const auto config = m_uvc_encoder;
    status = resources.configure(makeSclOutputConfigKey(kUvcSclId, kUvcSclPort),
        [scl, target, config] { return applyRecordingSclOutput(scl, target, config); },
        [this, scl, previous] { return restoreSclOutputPortConfig(scl, kUvcSclId, kUvcSclPort, previous); });
    if (status != 0) { return status; }
    status = resources.acquire_node(hal::HW_TYPE_VENC, kUvcEncoderId, [this] { return createUvcEncoder(); });
    if (status != 0) { return status; }
    status = resources.connect(hal::HW_TYPE_SCL, kUvcSclId, kUvcSclPort, hal::HW_TYPE_VENC, kUvcEncoderId, 0);
    if (status != 0) { return status; }
    status = resources.acquire_node(hal::HW_TYPE_UVC_SINK, kUvcSinkId, [this] { return createUvcSink(); });
    if (status != 0) { return status; }
    return resources.connect(hal::HW_TYPE_VENC, kUvcEncoderId, 0, hal::HW_TYPE_UVC_SINK, kUvcSinkId, 0);
}

int camera::restoreUvcPreparation()
{
    if (!m_uvc_preparation_snapshot) { return hal::CONTROL_OK; }
    if (!m_pipeline) { return hal::CONTROL_INVALID_STATE; }
    try {
        int status = m_pipeline->retry_reconfiguration();
        if (status != 0) { return status; }
        status = m_pipeline->release_feature(kUvcFeature);
        if (status != 0) { return status; }
        auto& snapshot = *m_uvc_preparation_snapshot;
        // releaseRecording可能部分失败，先完成旧申请的撤回，不能叠加一次prepare。
        if (snapshot.had_recording && !snapshot.recording_released) {
            status = releaseRecording();
            if (status != 0) { return status; }
            snapshot.recording_released = true;
        }
        if (snapshot.source_changed && snapshot.mode && m_preview_prepared) {
            status = reconfigurePreview(snapshot.preview, *snapshot.mode);
            if (status != 0) { return status; }
            snapshot.source_changed = false;
        }
        if (snapshot.had_recording && snapshot.recording_released) {
            m_recording_config = snapshot.recording;
            const hal::sensor_mode* mode = snapshot.mode ? &*snapshot.mode : nullptr;
            status = m_pipeline->prepare_feature("recording",
                [this, mode](hal::pipeline::resource_request& resources) {
                    return prepareRecordingResources(resources, nullptr, mode);
                });
            if (status != 0) {
                // 部分回退申请也要保留，下一次恢复先release再重新申请。
                snapshot.recording_released = !m_pipeline->get_feature_status("recording").exists;
                return status;
            }
            m_recording_prepared = true;
            if (snapshot.recording_output && snapshot.mode) {
                status = reconfigureRecordingSource(*snapshot.mode, nullptr,
                    &snapshot.recording, &*snapshot.recording_output);
                if (status != hal::CONTROL_OK) { snapshot.recording_released = false; return status; }
            }
            m_recording_request = snapshot.request;
            m_recording_failed = false;
        }
        m_uvc_stream_resources_ready = false;
        m_uvc_failed = false;
        m_preview_reconfiguration_error = hal::CONTROL_OK;
        m_uvc_preparation_snapshot.reset();
        return hal::CONTROL_OK;
    } catch (...) { return hal::CONTROL_INVALID_STATE; }
}

int camera::startUvcStream()
{
    if (!m_pipeline || !m_uvc_stream_resources_ready || m_uvc_failed ||
        m_uvc_preview_restore_pending) { return hal::CONTROL_INVALID_STATE; }
    const int status = m_pipeline->start_feature(kUvcFeature);
    if (status != 0 && status != hal::CONTROL_WOULD_BLOCK) { m_uvc_failed = true; }
    return status;
}

int camera::requestUvcKeyframe()
{
    if (!m_pipeline || !m_uvc_stream_resources_ready || !m_pipeline->get_feature_status(kUvcFeature).running) {
        return hal::CONTROL_INVALID_STATE;
    }
    const auto encoder = std::dynamic_pointer_cast<hal::hal_venc>(
        m_pipeline->get_node(hal::HW_TYPE_VENC, kUvcEncoderId));
    return encoder ? encoder->request_keyframe() : hal::CONTROL_INVALID_STATE;
}

int camera::startUvc(const hal::uvc_stream_config& config)
{
    if (m_pipeline && m_pipeline->get_feature_status(kUvcFeature).running) {
        return same_uvc_config(config, m_uvc_config) ? hal::CONTROL_OK : hal::CONTROL_RESOURCE_BUSY;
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

int camera::stopUvc()
{
    // 停止的是本次视频链路；不关闭USB设备服务或注销平台回调。
    return releaseUvcStream();
}

int camera::restoreUvcPreview()
{
    if (!m_uvc_preview_restore_pending) { return hal::CONTROL_OK; }
    if (!m_preview_prepared) {
        m_uvc_preview_restore_pending = false; m_uvc_preview_baseline.reset();
        return hal::CONTROL_OK;
    }
    // 显式恢复先完成pipeline回退，再解除自动重配的旧错误屏障。
    const int recovered = m_pipeline->retry_reconfiguration();
    if (recovered != hal::CONTROL_OK) { return recovered; }
    m_preview_reconfiguration_error = hal::CONTROL_OK;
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
        status = reconfigurePreview(m_uvc_preview_baseline->preview, *m_uvc_preview_baseline->mode);
    }
    if (status != 0) { m_uvc_preview_restore_pending = true; }
    else { m_uvc_preview_baseline.reset(); }
    return status;
}

int camera::releaseUvcStream()
{
    if (m_uvc_preparation_snapshot) { return restoreUvcPreparation(); }
    if (!m_pipeline) { return hal::CONTROL_OK; }
    int status = m_pipeline->retry_reconfiguration();
    if (status != 0) { return status; }
    const bool existed = m_pipeline->get_feature_status(kUvcFeature).exists;
    status = m_pipeline->release_feature(kUvcFeature);
    if (status != 0) { return status; }
    m_uvc_stream_resources_ready = false;
    m_uvc_failed = false;
    if (existed) { m_uvc_preview_restore_pending = true; }
    return restoreUvcPreview();
}
}

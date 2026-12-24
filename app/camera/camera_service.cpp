#include "camera_service.h"
#include "hal/hal_node_factory.h"
#include "hal/hal_pipeline.h"
#include "hal/hal_linux_fb.h"
#include "utils/logging.h"
#include "sensor_mode_selection.h"
#include "recording_selection.h"
#include "hal/hal_scl.h"
#include "hal/hal_bitstream_sink.h"
#include "hal/hal_preview_geometry.h"
#include <cerrno>
#include <ctime>
#include <algorithm>
#include <limits>
#include <utility>
#include <sys/stat.h>

namespace sx_app {

namespace {
// 与pipeline需求实现一致的逻辑角色，供现有运行查询/重配使用。
constexpr std::uint32_t kPreviewSclOutputPort = 1;
constexpr std::uint32_t kRecordingSclOutputPort = 0;
constexpr hal::node_id kSensorId = hal::kDefaultNodeId;
constexpr hal::node_id kIspId = hal::kDefaultNodeId;
constexpr hal::node_id kPreviewSclId = 0;
constexpr hal::node_id kRecordingSclId = 1;
constexpr hal::node_id kDisplayId = hal::kDefaultNodeId;
constexpr hal::node_id kRecordingEncoderId = hal::kDefaultNodeId;
constexpr hal::node_id kRecordingFileId = hal::kDefaultNodeId;
constexpr hal::sensor_mode kInitialRecordingSensorMode{3840, 2160, 30, 1};
bool sameEncoding(const hal::venc_config& a, const hal::venc_config& b);
}

camera_service::camera_service(hal::node_factory& factory, hal::pipeline& pipeline)
    : m_factory(factory), m_pipeline(&pipeline) {}

camera_service::~camera_service()
{
    // 正常路径显式调用 deinit，以便调用方处理错误；析构只尽力回收。
    if (deinit() != 0) {
        SV_LOG_ERROR("camera", "Camera destructor: cleanup failed");
    }
}

camera_status camera_service::getStatus() const
{
    camera_status state;
    state.preview_prepared = m_preview_prepared;
    state.preview_running = m_preview_running;
    state.recording_prepared = m_recording_prepared;
    state.recording_running = m_recording_running;
    state.recording_failed = m_recording_failed;
    state.recording_path = m_recording_path;
    state.recording_sequence = m_recording_sequence;
    state.source_restore_pending = m_recording_preparation_snapshot.has_value();
    state.preview_preparation_restore_pending = m_preview_preparation_snapshot.has_value();
    state.automatic_reconfiguration_status = m_preview_reconfiguration_error;
    if (!m_pipeline) { return state; }
    const auto sink = std::dynamic_pointer_cast<hal::hal_bitstream_sink>(
        m_pipeline->get_node(hal::HW_TYPE_BITSTREAM_SINK, kRecordingFileId));
    std::string created_path;
    if (sink && sink->get_created_path(created_path) == hal::CONTROL_OK) {
        state.recording_file_created = !created_path.empty() && created_path == m_recording_path;
    }
    const auto preview = m_pipeline->get_feature_status("preview");
    const auto recording = m_pipeline->get_feature_status("recording");
    state.preview_resources_present = preview.exists;
    state.recording_resources_present = recording.exists;
    state.preview_runtime_active = preview.runtime_active;
    state.recording_runtime_active = recording.runtime_active;
    state.preview_prepared = m_preview_prepared && preview.prepared;
    state.recording_prepared = m_recording_prepared && recording.prepared;
    state.preview_running = preview.running;
    state.recording_running = recording.running;
    state.recording_failed = m_recording_failed || recording.runtime_failed;
    state.preview_cleanup_status = preview.cleanup_status;
    state.recording_cleanup_status = recording.cleanup_status;
    state.preview_cleanup_required = preview.exists &&
        (!state.preview_prepared || preview.runtime_failed || preview.cleanup_status != hal::CONTROL_OK);
    state.recording_cleanup_required = recording.exists &&
        (!state.recording_prepared || state.recording_failed || recording.cleanup_status != hal::CONTROL_OK);
    state.preview_recovery_available = m_preview_prepared || m_preview_preparation_snapshot.has_value();
    state.reconfiguration_status = m_pipeline->reconfiguration_status();
    const auto sensor = std::dynamic_pointer_cast<hal::hal_sensor>(
        m_pipeline->get_node(hal::HW_TYPE_SENSOR, kSensorId));
    if (sensor) {
        hal::sensor_mode mode;
        state.sensor_query_status = sensor->get_mode(mode);
        if (state.sensor_query_status == hal::CONTROL_OK) { state.sensor = mode; }
    }
    const auto scl = std::dynamic_pointer_cast<hal::hal_scl>(
        m_pipeline->get_node(hal::HW_TYPE_SCL, kPreviewSclId));
    if (scl && m_preview_prepared) {
        hal::scl_output_config output;
        state.preview_query_status = scl->get_output_config(kPreviewSclOutputPort, output);
        if (state.preview_query_status == hal::CONTROL_OK) { state.preview_output = output; }
    }
    if (m_recording_prepared) { state.recording = m_recording_config; }
    return state;
}

// init/start 保留原有预览入口；stop/deinit 处理相机全部已准备功能。
int camera_service::init() { return preparePreview(); }
int camera_service::start() { return startPreview(); }
int camera_service::stop()
{
    const int restored = restorePreviewPreparation();
    if (restored != hal::CONTROL_OK) { return restored; }
    if (m_pipeline && m_pipeline->reconfiguration_status() != hal::CONTROL_OK) {
        const int recovered = retryPreviewReconfiguration();
        if (recovered != hal::CONTROL_OK) { return recovered; }
    }
    const int recording = stopRecording();
    const int preview = stopPreview();
    return recording != 0 ? recording : preview;
}
int camera_service::deinit()
{
    // 所有功能先停流，再逐个撤回资源；不因首个错误跳过另一功能停止。
    const int stopped = stop();
    if (stopped != 0) { return stopped; }
    const int recording = releaseRecording();
    const int preview = releasePreview();
    if (recording != 0 || preview != 0) { return recording != 0 ? recording : preview; }
    // 仅撤回本服务的preview/recording；UVC由独立服务和App协调模块收尾。
    return hal::CONTROL_OK;
}

int camera_service::checkPipelineReady() const
{
    return m_pipeline->is_initialized() ? hal::CONTROL_OK : hal::CONTROL_INVALID_STATE;
}

int camera_service::preparePreview(bool preserve_source)
{
    if (m_preview_preparation_snapshot) { return hal::CONTROL_INVALID_STATE; }
    if (m_preview_prepared) { return hal::CONTROL_OK; }
    if (m_recording_preparation_snapshot) { return hal::CONTROL_INVALID_STATE; }
    const int initialized = checkPipelineReady();
    if (initialized != hal::CONTROL_OK) { return initialized; }
    hal::preview_preparation preparation;
    hal::preview_result prepared;
    int status = hal::CONTROL_INVALID_STATE;
    try {
        const hal::preview_request request{kInitialRecordingSensorMode, m_preview_output, preserve_source};
        status = m_pipeline->resolve_preview(m_factory, request, preparation);
        // 本阶段保留现有录像预热优先级/恢复快照，节点组合和申请交给pipeline。
        if (status == hal::CONTROL_OK) { status = coordinatePreviewPreparation(preparation.source()); }
        if (status == hal::CONTROL_OK) { status = m_pipeline->prepare_preview(std::move(preparation), prepared); }
    } catch (...) { status = hal::CONTROL_INVALID_STATE; }
    if (status != hal::CONTROL_OK) {
        const int restored = restorePreviewPreparation();
        SV_LOG_ERROR("camera", "Camera preparation failed, status=%d, cleanup=%d, source_recovery=%d",
                     status, m_pipeline->feature_cleanup_status("preview"), restored);
        return status;
    }
    // prepare与原有预热重配都完成后才删除用于恢复旧录像意图的记录。
    m_preview_preparation_snapshot.reset();
    m_preview_output = prepared.output;
    m_preview_release_config = prepared.release_output;
    m_preview_prepared = true;
    resetDisplayRotationQuery();
    SV_LOG_INFO("camera", "Camera: Sensor -> ISP -> SCL -> fb prepared (not streaming)");
    return hal::CONTROL_OK;
}

int camera_service::coordinatePreviewPreparation(const hal::sensor_mode& target)
{
    if (m_pipeline->reconfiguration_status() != hal::CONTROL_OK) { return hal::CONTROL_INVALID_STATE; }
    const auto preview = m_pipeline->get_feature_status("preview");
    if (preview.exists) { return hal::CONTROL_INVALID_STATE; }
    const auto sensor = std::dynamic_pointer_cast<hal::hal_sensor>(m_pipeline->get_node(hal::HW_TYPE_SENSOR, kSensorId));
    if (!sensor) { return hal::CONTROL_OK; } // 新源在资源申请中按target初始化。
    hal::sensor_mode current;
    int status = sensor->get_mode(current);
    if (status != hal::CONTROL_OK) { return status; }
    const bool changed = current.width != target.width || current.height != target.height ||
        std::uint64_t(current.fps_num) * target.fps_den != std::uint64_t(target.fps_num) * current.fps_den;
    if (!changed) { return hal::CONTROL_OK; }
    if (m_recording_running) { return hal::CONTROL_WOULD_BLOCK; }
    if (!m_recording_prepared || m_recording_failed) { return hal::CONTROL_INVALID_STATE; }
    const auto scl = std::dynamic_pointer_cast<hal::hal_scl>(m_pipeline->get_node(hal::HW_TYPE_SCL, kRecordingSclId));
    if (!scl) { return hal::CONTROL_INVALID_STATE; }
    preview_preparation_snapshot snapshot;
    snapshot.mode = current;
    snapshot.config = m_recording_config;
    snapshot.request = m_recording_request;
    status = scl->get_output_config(kRecordingSclOutputPort, snapshot.output);
    if (status != hal::CONTROL_OK) { return status; }
    recording_request next;
    if (m_recording_request) { next = *m_recording_request; }
    else {
        next.encoder = m_recording_config.encoder;
        next.size_selection = recording_size_selection::explicit_size;
        next.bitrate_selection = recording_bitrate_selection::explicit_bitrate;
    }
    if (next.size_selection == recording_size_selection::explicit_size &&
        std::uint64_t(next.encoder.width) * target.height != std::uint64_t(next.encoder.height) * target.width) {
        next.size_selection = recording_size_selection::automatic_maximum;
        next.encoder.width = next.encoder.height = 0;
    }
    m_preview_preparation_snapshot = snapshot;
    status = reconfigureRecordingSource(target, &next);
    if (status == hal::CONTROL_OK) {
        m_preview_preparation_snapshot->source_changed = true;
        m_recording_request = next;
    }
    return status;
}

int camera_service::reconfigureRecordingSource(const hal::sensor_mode& target, const recording_request* request,
    const recording_config* exact_config, const hal::scl_output_config* exact_output)
{
    if (!m_recording_prepared || m_recording_running || m_recording_failed || !m_recording_release_config) {
        return hal::CONTROL_INVALID_STATE;
    }
    hal::video_reconfiguration_request intent;
    intent.source = target;
    intent.recording = recordingReconfigurationRequest();
    if (request) { intent.recording->selection_override = *request; }
    if (exact_config) { intent.recording->exact_encoder = exact_config->encoder; }
    if (exact_output) { intent.recording->exact_output = *exact_output; }
    const auto result = m_pipeline->reconfigure_video(intent);
    if (result.status == hal::CONTROL_OK) { m_recording_config.encoder = *result.encoder; }
    return result.status;
}

int camera_service::restorePreviewPreparation()
{
    if (!m_preview_preparation_snapshot) { return hal::CONTROL_OK; }
    if (!m_pipeline) { return hal::CONTROL_INVALID_STATE; }
    try {
        int status = m_pipeline->retry_reconfiguration();
        if (status != hal::CONTROL_OK) { return status; }
        // 预览失败可能留下申请，必须先清理再重配仍由录像持有的公共源。
        status = m_pipeline->release_feature("preview");
        if (status != hal::CONTROL_OK) { return status; }
        const auto snapshot = *m_preview_preparation_snapshot;
        if (snapshot.source_changed) {
            status = reconfigureRecordingSource(snapshot.mode, nullptr, &snapshot.config, &snapshot.output);
            if (status != hal::CONTROL_OK) { return status; }
        }
        m_recording_config = snapshot.config;
        m_recording_request = snapshot.request;
        m_preview_preparation_snapshot.reset();
        m_preview_release_config.reset();
        m_preview_prepared = false;
        m_preview_running = false;
        return hal::CONTROL_OK;
    } catch (...) {
        // 保留快照，允许显式恢复再次处理，析构清理也不能抛出异常。
        return hal::CONTROL_INVALID_STATE;
    }
}

int camera_service::releasePreview()
{
    const int restored = restorePreviewPreparation();
    if (restored != hal::CONTROL_OK) { return restored; }
    // 未恢复的首次录像准备仍依赖此预览，须先 releaseRecording 完成清理/恢复。
    if (m_recording_preparation_snapshot) { return hal::CONTROL_INVALID_STATE; }
    if (m_pipeline && m_pipeline->reconfiguration_status() != hal::CONTROL_OK) {
        const int recovered = retryPreviewReconfiguration();
        if (recovered != hal::CONTROL_OK) { return recovered; }
    }
    m_preview_prepared = false;
    resetDisplayRotationQuery();
    const int status = m_pipeline ? m_pipeline->release_feature("preview") : hal::CONTROL_OK;
    if (status == hal::CONTROL_OK) {
        m_preview_running = false;
        m_preview_release_config.reset();
        m_preview_output = {true, {}, kPreviewPortraitWidth, kPreviewPortraitHeight};
    }
    return status;
}

void camera_service::resetDisplayRotationQuery()
{
    m_display_rotation_unsupported = false;
    m_display_rotation_known = false;
    m_display_rotation = hal::display_rotation::ROTATION_0;
    m_display_rotation_query_status = hal::CONTROL_OK;
    m_preview_reconfiguration_error = hal::CONTROL_OK;
    return;
}

int camera_service::pollDisplayRotation(bool preserve_source)
{
    if (m_preview_preparation_snapshot) { return hal::CONTROL_INVALID_STATE; }
    if (m_recording_preparation_snapshot) { return hal::CONTROL_INVALID_STATE; }
    if (m_preview_reconfiguration_error != hal::CONTROL_OK) {
        return m_preview_reconfiguration_error;
    }
    if (!m_preview_prepared || !m_pipeline) { return hal::CONTROL_INVALID_STATE; }
    if (m_display_rotation_unsupported) { return hal::CONTROL_UNSUPPORTED; }
    const auto display = std::dynamic_pointer_cast<hal::hal_display>(
        m_pipeline->get_node(hal::HW_TYPE_LINUX_FB, kDisplayId));
    if (!display) { return hal::CONTROL_INVALID_STATE; }
    hal::display_rotation rotation;
    const auto status = display->get_rotation(rotation);
    if (status != hal::CONTROL_OK) {
        if (status != m_display_rotation_query_status) {
            SV_LOG_WARN("camera", "Camera: display rotation query status=%d", status);
        }
        m_display_rotation_query_status = status;
        if (status == hal::CONTROL_UNSUPPORTED) { m_display_rotation_unsupported = true; }
        // 保留上次方向；暂时读取失败不影响正在运行的预览或录像。
        return status;
    }
    // 活跃编码只更新显示呈现，不暂停/解绑公共源或修改SCL媒体信息。
    const int presented = display->set_presentation_rotation(rotation);
    if (presented != hal::CONTROL_OK && presented != hal::CONTROL_UNSUPPORTED) { return presented; }
    if (m_display_rotation_query_status != hal::CONTROL_OK) {
        SV_LOG_INFO("camera", "Camera: display rotation query recovered");
    }
    m_display_rotation_query_status = hal::CONTROL_OK;
    if (!m_display_rotation_known) {
        SV_LOG_INFO("camera", "Camera: initial display rotation=%u degrees", static_cast<unsigned>(rotation));
    } else if (rotation != m_display_rotation) {
        SV_LOG_INFO("camera", "Camera: display rotation changed %u -> %u degrees",
             static_cast<unsigned>(m_display_rotation), static_cast<unsigned>(rotation));
    }
    m_display_rotation = rotation;
    m_display_rotation_known = true;
    if (preserve_source || m_recording_running || m_recording_failed) {
        // 无平台呈现能力时明确反馈，不以更新方向缓存假称画面已适配。
        return presented;
    }
    hal::sensor_mode target_mode;
    const int selected = selectPreviewSensorMode(rotation, target_mode);
    if (selected != hal::CONTROL_OK) { return selected; }
    hal::scl_output_config config;
    const int configured = buildPreviewOutputConfig(*display, target_mode, config);
    // 旧显示实现可能仅支持方向查询，不支持尺寸建议，保持原预览。
    if (configured == hal::CONTROL_UNSUPPORTED) { return hal::CONTROL_OK; }
    if (configured != hal::CONTROL_OK) { return configured; }
    // 建议尺寸可能由另一次驱动读取生成；若期间方向又变化，本次不拆链。
    hal::display_rotation confirmed_rotation;
    const int confirmed = display->get_rotation(confirmed_rotation);
    if (confirmed != hal::CONTROL_OK) { return confirmed; }
    if (confirmed_rotation != rotation) { return hal::CONTROL_WOULD_BLOCK; }
    const auto sensor = std::dynamic_pointer_cast<hal::hal_sensor>(
        m_pipeline->get_node(hal::HW_TYPE_SENSOR, kSensorId));
    if (!sensor) { return hal::CONTROL_INVALID_STATE; }
    hal::sensor_mode current;
    const int queried = sensor->get_mode(current);
    if (queried != hal::CONTROL_OK) { return queried; }
    if (config.width == m_preview_output.width && config.height == m_preview_output.height &&
        current.width == target_mode.width && current.height == target_mode.height &&
        std::uint64_t(current.fps_num) * target_mode.fps_den ==
        std::uint64_t(target_mode.fps_num) * current.fps_den) {
        return hal::CONTROL_OK;
    }
    const int rebuilt = reconfigurePreview(config, target_mode);
    // 观测方向和成功应用的配置分别保存；失败不会提交新尺寸。
    m_display_rotation = rotation;
    m_display_rotation_known = true;
    return rebuilt;
}

int camera_service::buildPreviewOutputConfig(const hal::hal_display& display,
                                     const hal::sensor_mode& source,
                                     hal::scl_output_config& config) const
{
    hal::display_size area;
    const int query = display.get_recommended_input_size(area);
    if (query != hal::CONTROL_OK) { return query; }
    auto scl = std::dynamic_pointer_cast<hal::hal_scl>(
        m_pipeline->get_node(hal::HW_TYPE_SCL, kPreviewSclId));
    if (!scl) { return hal::CONTROL_INVALID_STATE; }
    hal::scl_output_capabilities caps;
    const auto status = scl->get_output_capabilities(kPreviewSclOutputPort, caps);
    if (status != hal::CONTROL_OK) { return status; }
    return hal::fit_preview_output(area, caps, source, config);
}

int camera_service::selectPreviewSensorMode(hal::display_rotation rotation, hal::sensor_mode& selected) const
{
    const auto sensor = std::dynamic_pointer_cast<hal::hal_sensor>(
        m_pipeline->get_node(hal::HW_TYPE_SENSOR, kSensorId));
    if (!sensor) { return hal::CONTROL_INVALID_STATE; }
    hal::sensor_mode current;
    auto status = sensor->get_mode(current);
    if (status != hal::CONTROL_OK) { return status; }
    // 录像运行时保持实际模式；停止后的预热资源可参加同一重配计划。
    if (m_recording_running || m_recording_failed) {
        selected = current;
        return hal::CONTROL_OK;
    }
    std::vector<hal::sensor_mode> modes;
    status = sensor->get_supported_modes(modes);
    if (status != hal::CONTROL_OK) { return status; }
    const bool landscape = rotation == hal::display_rotation::ROTATION_90 ||
                           rotation == hal::display_rotation::ROTATION_270;
    constexpr std::uint32_t kAdaptiveFps = 30;
    return select_adaptive_sensor_mode(modes, landscape, kAdaptiveFps, 1, selected);
}

int camera_service::reconfigurePreview(const hal::scl_output_config& config, const hal::sensor_mode& mode)
{
    if (!m_preview_prepared || !m_pipeline || !m_preview_release_config) {
        return hal::CONTROL_INVALID_STATE;
    }
    // 正在录像或待清理时不得暂停公共源；未运行的预热资源可一起重配。
    if (m_recording_running || m_recording_failed) {
        return hal::CONTROL_WOULD_BLOCK;
    }
    if (m_recording_prepared && !m_recording_release_config) { return hal::CONTROL_INVALID_STATE; }
    hal::video_reconfiguration_request intent;
    intent.source = mode;
    intent.preview = hal::preview_reconfiguration_request{config, *m_preview_release_config};
    if (m_recording_prepared) { intent.recording = recordingReconfigurationRequest(); }
    const auto result = m_pipeline->reconfigure_video(intent);
    const int status = result.status;
    if (status == hal::CONTROL_OK) {
        m_preview_output = config;
        if (m_recording_prepared) { m_recording_config.encoder = *result.encoder; }
        SV_LOG_INFO("camera", "Camera: preview resized to %ux%u (nodes retained)", config.width, config.height);
    } else if (result.execution_attempted && status != hal::CONTROL_WOULD_BLOCK && status != hal::CONTROL_RESOURCE_BUSY) {
        m_preview_reconfiguration_error = status;
        SV_LOG_ERROR("camera", "Camera: preview reconfiguration failed, status=%d, recovery=%d; automatic resizing suspended",
             status, m_pipeline->reconfiguration_status());
    }
    return status;
}

hal::recording_reconfiguration_request camera_service::recordingReconfigurationRequest() const
{
    hal::recording_reconfiguration_request request;
    request.current = m_recording_config.encoder;
    request.selection = m_recording_request;
    request.release_output = *m_recording_release_config;
    return request;
}

int camera_service::retryPreviewReconfiguration()
{
    if (m_preview_preparation_snapshot) { return restorePreviewPreparation(); }
    if (!m_pipeline || !m_preview_prepared) { return hal::CONTROL_INVALID_STATE; }
    const int status = m_pipeline->retry_reconfiguration();
    if (status != hal::CONTROL_OK) { return status; }
    // 恢复接口恢复旧配置，而不是重新执行失败的目标请求。
    m_preview_running = m_pipeline->node_running_count(
        hal::make_node_name(hal::HW_TYPE_SCL, kPreviewSclId)) != 0;
    m_preview_reconfiguration_error = hal::CONTROL_OK;
    return restoreRecordingPreparation();
}

int camera_service::startPreview()
{
    if (m_preview_preparation_snapshot) { return hal::CONTROL_INVALID_STATE; }
    if (m_recording_preparation_snapshot) { return hal::CONTROL_INVALID_STATE; }
    if (m_pipeline && m_pipeline->reconfiguration_status() != hal::CONTROL_OK) {
        return hal::CONTROL_INVALID_STATE;
    }
    if (!m_preview_prepared || !m_pipeline) { return hal::CONTROL_INVALID_STATE; }
    const int status = m_pipeline->start_feature("preview");
    if (status == 0) { m_preview_running = true; }
    if (status != 0) { m_preview_prepared = false; }
    return status;
}

int camera_service::stopPreview()
{
    if (m_pipeline && m_pipeline->reconfiguration_status() != hal::CONTROL_OK) {
        const int recovered = retryPreviewReconfiguration();
        if (recovered != hal::CONTROL_OK) { return recovered; }
    }
    if (!m_pipeline) { return hal::CONTROL_OK; }
    const int status = m_pipeline->stop_feature("preview");
    if (status == 0) { m_preview_running = false; }
    if (status != 0) { m_preview_prepared = false; }
    return status;
}

namespace {
bool sameEncoding(const hal::venc_config& a, const hal::venc_config& b)
{
    return a.codec == b.codec && a.width == b.width && a.height == b.height &&
        std::uint64_t(a.fps_num) * b.fps_den == std::uint64_t(b.fps_num) * a.fps_den &&
        a.rate_control == b.rate_control && a.bitrate_bps == b.bitrate_bps &&
        a.gop_frames == b.gop_frames;
}

bool validRecordingConfig(const hal::venc_config& config)
{
    const bool codec = config.codec == hal::video_codec::H264 ||
        config.codec == hal::video_codec::H265 || config.codec == hal::video_codec::MJPEG;
    // 公共源当前为 4K/30；更大规格须先扩展公共源协商，不自动修改已有预览。
    return codec && config.width && config.height && config.width <= 3840 && config.height <= 2160 &&
        config.fps_num && config.fps_den &&
        std::uint64_t(config.fps_num) <= std::uint64_t(30) * config.fps_den &&
        config.rate_control == hal::rate_control_mode::CBR && config.bitrate_bps &&
        (config.codec == hal::video_codec::MJPEG || config.gop_frames);
}
}

int camera_service::prepareRecording(const recording_config& config)
{
    if (m_preview_preparation_snapshot) { return hal::CONTROL_INVALID_STATE; }
    if (!validRecordingConfig(config.encoder)) { return hal::CONTROL_INVALID_ARGUMENT; }
    if (m_recording_failed) { return hal::CONTROL_INVALID_STATE; }
    if (m_recording_prepared) {
        return sameEncoding(config.encoder, m_recording_config.encoder) ?
            hal::CONTROL_OK : hal::CONTROL_INVALID_STATE;
    }
    const int initialized = checkPipelineReady();
    if (initialized != 0) { return initialized; }
    const int status = prepareRecordingPipeline(config);
    if (status != 0) {
        const int cleanup = m_pipeline->feature_cleanup_status("recording");
        SV_LOG_ERROR("camera", "Camera recording prepare failed, status=%d, cleanup=%d", status, cleanup);
        return status;
    }
    m_recording_prepared = true;
    m_recording_request.reset();
    return hal::CONTROL_OK;
}

int camera_service::prepareRecording(const recording_request& request)
{
    if (m_preview_preparation_snapshot) { return hal::CONTROL_INVALID_STATE; }
    const int valid = validate_recording_request(request);
    if (valid != hal::CONTROL_OK) { return valid; }
    if (m_recording_preparation_snapshot) { return hal::CONTROL_INVALID_STATE; }
    if (m_recording_failed) { return hal::CONTROL_INVALID_STATE; }
    if (m_recording_prepared) {
        // 自动字段未使用的宽高/码率不影响请求等价性。
        if (!m_recording_request) { return hal::CONTROL_INVALID_STATE; }
        auto left = request.encoder;
        auto right = m_recording_request->encoder;
        if (request.size_selection == recording_size_selection::automatic_maximum) {
            left.width = right.width = 0; left.height = right.height = 0;
        }
        if (request.bitrate_selection == recording_bitrate_selection::recommended) {
            left.bitrate_bps = right.bitrate_bps = 0;
        }
        return request.size_selection == m_recording_request->size_selection &&
            request.bitrate_selection == m_recording_request->bitrate_selection && sameEncoding(left, right)
            ? hal::CONTROL_OK : hal::CONTROL_INVALID_STATE;
    }
    const int initialized = checkPipelineReady();
    if (initialized != 0) { return initialized; }
    const auto previous = m_recording_config;
    int status = hal::CONTROL_INVALID_STATE;
    hal::recording_pipeline_result prepared;
    try {
        hal::recording_pipeline_request intent;
        intent.initial_source = kInitialRecordingSensorMode;
        intent.selection = request;
        hal::recording_preparation preparation;
        status = m_pipeline->resolve_recording(m_factory, intent, preparation);
        if (status == hal::CONTROL_OK) { status = coordinateRecordingPreparation(preparation); }
        if (status == hal::CONTROL_OK) { status = m_pipeline->prepare_recording(std::move(preparation), prepared); }
    } catch (...) {
        // pipeline已尝试撤回本次申请；业务层沿用旧快照恢复公共源。
        status = hal::CONTROL_INVALID_STATE;
        SV_LOG_ERROR("camera", "Camera: exception during recording preparation");
    }
    if (status != 0) {
        m_recording_config = previous;
        const int restored = restoreRecordingPreparation();
        if (restored != hal::CONTROL_OK) { SV_LOG_ERROR("camera", "Camera: preparation source recovery=%d", restored); }
        SV_LOG_ERROR("camera", "Camera recording selection/prepare failed, status=%d, cleanup=%d", status,
             m_pipeline->feature_cleanup_status("recording"));
        return status;
    }
    m_recording_config.encoder = prepared.encoder;
    m_recording_release_config = prepared.release_output;
    m_recording_request = request;
    m_recording_prepared = true;
    m_recording_preparation_snapshot.reset();
    return hal::CONTROL_OK;
}

int camera_service::prepareRecordingPipeline(const recording_config& config, const hal::sensor_mode* source)
{
    hal::recording_pipeline_request intent;
    intent.encoder = config.encoder;
    if (source) { intent.source_override = *source; }
    hal::recording_preparation preparation;
    int status = m_pipeline->resolve_recording(m_factory, intent, preparation);
    if (status != hal::CONTROL_OK) { return status; }
    hal::recording_pipeline_result prepared;
    status = m_pipeline->prepare_recording(std::move(preparation), prepared);
    if (status == hal::CONTROL_OK) {
        m_recording_config = config;
        m_recording_config.encoder = prepared.encoder;
        m_recording_release_config = prepared.release_output;
    }
    return status;
}

int camera_service::coordinateRecordingPreparation(const hal::recording_preparation& preparation)
{
    const auto previous = preparation.previous_source();
    const bool source_exists = previous.has_value();
    const auto current = previous.value_or(kInitialRecordingSensorMode);
    const auto target = preparation.source();
    const bool changed = current.width != target.width || current.height != target.height ||
        std::uint64_t(current.fps_num) * target.fps_den != std::uint64_t(target.fps_num) * current.fps_den;
    if (!source_exists || !m_preview_prepared) {
        return source_exists && changed ? hal::CONTROL_RESOURCE_BUSY : hal::CONTROL_OK;
    }
    if (!preparation.has_display()) { return changed ? hal::CONTROL_UNSUPPORTED : hal::CONTROL_OK; }
    hal::scl_output_config preview;
    int status = preparation.preview_output(preview);
    if (status == hal::CONTROL_UNSUPPORTED && !changed) { return hal::CONTROL_OK; }
    if (status != hal::CONTROL_OK) { return status; }
    if (!changed && preview.width == m_preview_output.width && preview.height == m_preview_output.height) {
        return hal::CONTROL_OK;
    }
    const auto scl = std::dynamic_pointer_cast<hal::hal_scl>(
        m_pipeline->get_node(hal::HW_TYPE_SCL, kPreviewSclId));
    if (!scl) { return hal::CONTROL_INVALID_STATE; }
    preparation_snapshot snapshot;
    snapshot.mode = current;
    status = scl->get_output_config(kPreviewSclOutputPort, snapshot.preview);
    if (status != hal::CONTROL_OK) { return status; }
    m_recording_preparation_snapshot = snapshot;
    status = reconfigurePreview(preview, target);
    if (status != hal::CONTROL_OK && m_pipeline->reconfiguration_status() == hal::CONTROL_OK) {
        // 预检查拒绝或 pipeline 已恢复到调整前状态，无需再提交一次重配。
        m_recording_preparation_snapshot.reset();
    }
    return status;
}

int camera_service::restoreRecordingPreparation()
{
    if (!m_recording_preparation_snapshot) { return hal::CONTROL_OK; }
    if (!m_pipeline || m_pipeline->reconfiguration_status() != hal::CONTROL_OK ||
        m_pipeline->feature_cleanup_status("recording") != hal::CONTROL_OK) {
        return hal::CONTROL_INVALID_STATE;
    }
    const auto snapshot = *m_recording_preparation_snapshot;
    const int status = reconfigurePreview(snapshot.preview, snapshot.mode);
    if (status == hal::CONTROL_OK) {
        m_recording_preparation_snapshot.reset();
        m_preview_reconfiguration_error = hal::CONTROL_OK;
    }
    return status;
}

int camera_service::getRecordingSelection(resolved_recording_config& selection) const
{
    if (m_preview_preparation_snapshot || !m_recording_prepared || !m_recording_request) { return hal::CONTROL_INVALID_STATE; }
    selection = {*m_recording_request, m_recording_config};
    return hal::CONTROL_OK;
}

int camera_service::queryRecordingCapabilities(const recording_capability_query& query,
                                       recording_capabilities& capabilities) const
{
    recording_request request;
    request.encoder.codec = query.codec;
    request.encoder.fps_num = query.fps_num;
    request.encoder.fps_den = query.fps_den;
    const auto validated = validate_recording_request(request);
    if (validated != hal::CONTROL_OK) { return validated; }
    if (!m_pipeline || !m_recording_prepared || m_recording_failed || m_recording_preparation_snapshot || m_preview_preparation_snapshot ||
        m_pipeline->reconfiguration_status() != hal::CONTROL_OK) { return hal::CONTROL_INVALID_STATE; }
    for (const auto* feature : {"preview", "recording"}) {
        const auto state = m_pipeline->get_feature_status(feature);
        if (state.exists && (!state.prepared || state.runtime_failed || state.cleanup_status != hal::CONTROL_OK)) {
            return hal::CONTROL_INVALID_STATE;
        }
    }
    const auto sensor = std::dynamic_pointer_cast<hal::hal_sensor>(
        m_pipeline->get_node(hal::HW_TYPE_SENSOR, kSensorId));
    const auto scl = std::dynamic_pointer_cast<hal::hal_scl>(
        m_pipeline->get_node(hal::HW_TYPE_SCL, kRecordingSclId));
    const auto encoder = std::dynamic_pointer_cast<hal::hal_venc>(
        m_pipeline->get_node(hal::HW_TYPE_VENC, kRecordingEncoderId));
    if (!sensor || !scl || !encoder) { return hal::CONTROL_INVALID_STATE; }
    recording_selection_context context;
    auto status = sensor->get_mode(context.sensor);
    if (status != hal::CONTROL_OK) { return status; }
    const auto sensor_mode = context.sensor;
    status = scl->get_output_capabilities(kRecordingSclOutputPort, context.scl_capabilities);
    if (status != hal::CONTROL_OK) { return status; }
    const auto input = scl->get_inport(0);
    hal::media_info media;
    if (!input) { return hal::CONTROL_INVALID_STATE; }
    status = input->get_media_info(media);
    if (status != hal::CONTROL_OK) { return status; }
    // 核对实际输入，不能把Sensor OutSize当成已经绑定的VIF ROI。
    if (!media.width || !media.height || !media.fps_num || !media.fps_den ||
        std::uint64_t(media.width) * context.sensor.height !=
        std::uint64_t(media.height) * context.sensor.width) { return hal::CONTROL_UNSUPPORTED; }
    context.direction = context.sensor.width > context.sensor.height
        ? recording_direction::landscape : recording_direction::portrait;
    if (!m_recording_running) {
        const auto display = std::dynamic_pointer_cast<hal::hal_display>(
            m_pipeline->get_node(hal::HW_TYPE_LINUX_FB, kDisplayId));
        if (display) {
            hal::display_rotation rotation;
            status = display->get_rotation(rotation);
            if (status == hal::CONTROL_OK) {
                const bool landscape = rotation == hal::display_rotation::ROTATION_90 ||
                                       rotation == hal::display_rotation::ROTATION_270;
                if (landscape != (context.direction == recording_direction::landscape)) {
                    return hal::CONTROL_WOULD_BLOCK;
                }
            } else if (status != hal::CONTROL_UNSUPPORTED) { return status; }
        }
    }
    // 同时约束实际SCL输入的尺寸/帧率，避免候选允许超出实际输入的放大。
    context.sensor.width = std::min(context.sensor.width, media.width);
    context.sensor.height = std::min(context.sensor.height, media.height);
    if (std::uint64_t(media.fps_num) * context.sensor.fps_den <
        std::uint64_t(context.sensor.fps_num) * media.fps_den) {
        context.sensor.fps_num = media.fps_num;
        context.sensor.fps_den = media.fps_den;
    }
    std::vector<hal::venc_profile> candidates;
    status = encoder->get_supported_profiles(candidates);
    if (status != hal::CONTROL_OK) { return status; }
    recording_capabilities selected;
    selected.query = query;
    selected.sensor = sensor_mode;
    status = filter_recording_profiles(request, context, candidates, selected.profiles);
    if (status != hal::CONTROL_OK) { return status; }
    capabilities = std::move(selected);
    return hal::CONTROL_OK;
}

int camera_service::buildRecordingPath(std::string& path) const
{
    const char* directory = "/tmp";
    struct stat metadata{};
    if (::stat("/sdcard", &metadata) == 0) {
        if (S_ISDIR(metadata.st_mode)) { directory = "/sdcard"; }
    } else if (errno != ENOENT) {
        const int error = errno;
        SV_LOG_ERROR("camera", "Recording path failed: stage=stat_directory path=/sdcard errno=%d", error);
        return hal::CONTROL_INVALID_STATE;
    }
    const auto now = std::time(nullptr);
    std::tm local{};
    char timestamp[32];
    if (now == std::time_t(-1)) {
        const int error = errno;
        SV_LOG_ERROR("camera", "Recording path failed: stage=time errno=%d", error);
        return hal::CONTROL_INVALID_STATE;
    }
    if (!localtime_r(&now, &local)) {
        const int error = errno;
        SV_LOG_ERROR("camera", "Recording path failed: stage=localtime errno=%d", error);
        return hal::CONTROL_INVALID_STATE;
    }
    if (std::strftime(timestamp, sizeof(timestamp), "%Y%m%d_%H%M%S", &local) == 0) {
        SV_LOG_ERROR("camera", "Recording path failed: stage=format_timestamp");
        return hal::CONTROL_INVALID_STATE;
    }
    const char* extension = nullptr;
    switch (m_recording_config.encoder.codec) {
    case hal::video_codec::H264: extension = ".h264"; break;
    case hal::video_codec::H265: extension = ".h265"; break;
    case hal::video_codec::MJPEG: extension = ".mjpg"; break;
    default:
        SV_LOG_ERROR("camera", "Recording path failed: stage=codec codec=%u",
                     static_cast<unsigned>(m_recording_config.encoder.codec));
        return hal::CONTROL_UNSUPPORTED;
    }
    const std::string candidate = std::string(directory) + "/record_" + timestamp + extension;
    // 防止同一秒重复录制覆盖旧文件；实际原子防重名由 sink 创建文件时保证。
    const int queried = ::lstat(candidate.c_str(), &metadata);
    const int error = queried == 0 ? 0 : errno;
    if (queried == 0 || error != ENOENT) {
        SV_LOG_ERROR("camera", "Recording path failed: stage=lstat_candidate path=%s exists=%d errno=%d",
                     candidate.c_str(), queried == 0, error);
        return hal::CONTROL_INVALID_STATE;
    }
    path = candidate;
    return hal::CONTROL_OK;
}

int camera_service::startRecording()
{
    if (m_preview_preparation_snapshot) { return hal::CONTROL_INVALID_STATE; }
    if (m_pipeline && m_pipeline->reconfiguration_status() != hal::CONTROL_OK) {
        return hal::CONTROL_INVALID_STATE;
    }
    if (!m_pipeline || !m_recording_prepared || m_recording_failed) {
        return hal::CONTROL_INVALID_STATE;
    }
    if (m_recording_running) { return hal::CONTROL_OK; }
    auto sink = std::dynamic_pointer_cast<hal::hal_bitstream_sink>(m_pipeline->get_node(hal::HW_TYPE_BITSTREAM_SINK, kRecordingFileId));
    if (!sink) { return hal::CONTROL_UNSUPPORTED; }
    if (m_recording_sequence == std::numeric_limits<std::uint64_t>::max()) { return hal::CONTROL_INVALID_STATE; }
    m_recording_path.clear();
    std::string path;
    int status = buildRecordingPath(path);
    if (status == 0) {
        status = sink->set_path(path);
        if (status != 0) {
            SV_LOG_ERROR("camera", "Recording start failed: stage=set_sink_path path=%s status=%d sequence=%llu",
                         path.c_str(), status, static_cast<unsigned long long>(m_recording_sequence));
        }
    }
    if (status != 0) { return status; }
    m_recording_path = path;
    ++m_recording_sequence;
    status = m_pipeline->start_feature("recording");
    if (status != 0) {
        if (status != hal::CONTROL_WOULD_BLOCK) { m_recording_failed = true; }
        return status;
    }
    m_recording_running = true;
    SV_LOG_INFO("camera", "Camera recording started: %s", path.c_str());
    return hal::CONTROL_OK;
}

int camera_service::stopRecording()
{
    if (!m_pipeline) { return hal::CONTROL_OK; }
    // 重配恢复未完成不是录像自身的启停失败，不污染录像失败标志。
    if (m_pipeline->reconfiguration_status() != hal::CONTROL_OK) {
        return hal::CONTROL_INVALID_STATE;
    }
    const int status = m_pipeline->stop_feature("recording");
    if (status == 0) { m_recording_running = false; }
    else if (status != hal::CONTROL_WOULD_BLOCK) { m_recording_failed = true; }
    return status;
}

int camera_service::releaseRecording()
{
    const int restored = restorePreviewPreparation();
    if (restored != hal::CONTROL_OK) { return restored; }
    if (!m_pipeline) { return hal::CONTROL_OK; }
    if (m_pipeline->reconfiguration_status() != hal::CONTROL_OK) {
        const int recovered = retryPreviewReconfiguration();
        if (recovered != hal::CONTROL_OK) { return recovered; }
    }
    const int stopped = stopRecording();
    if (stopped != 0) { return stopped; }
    const int status = m_pipeline->release_feature("recording");
    if (status == 0) {
        m_recording_prepared = false;
        m_recording_failed = false;
        m_recording_request.reset();
        m_recording_release_config.reset();
    }
    if (status == hal::CONTROL_OK) { return restoreRecordingPreparation(); }
    return status;
}

}

namespace sx_app {
int camera_service::queryExposure(hal::exposure_status& value) const
{
    if (!m_pipeline) { return hal::CONTROL_INVALID_STATE; }
    const auto isp = std::dynamic_pointer_cast<hal::hal_isp>(m_pipeline->get_node(hal::HW_TYPE_ISP, kIspId));
    return isp ? isp->query_exposure(value) : hal::CONTROL_INVALID_STATE;
}
int camera_service::setAutoExposure(bool automatic)
{
    if (!m_pipeline) { return hal::CONTROL_INVALID_STATE; }
    const auto isp = std::dynamic_pointer_cast<hal::hal_isp>(m_pipeline->get_node(hal::HW_TYPE_ISP, kIspId));
    return isp ? isp->set_auto_exposure(automatic) : hal::CONTROL_INVALID_STATE;
}
int camera_service::setExposureTime(std::uint32_t us)
{
    if (!m_pipeline) { return hal::CONTROL_INVALID_STATE; }
    const auto isp = std::dynamic_pointer_cast<hal::hal_isp>(m_pipeline->get_node(hal::HW_TYPE_ISP, kIspId));
    return isp ? isp->set_exposure_time(us) : hal::CONTROL_INVALID_STATE;
}
}

namespace sx_app {
camera_service::video_state camera_service::videoState() const
{
    return {m_preview_prepared, m_recording_prepared, m_preview_output, m_recording_config, m_recording_request};
}
int camera_service::previewOutputForSource(const hal::sensor_mode& source, hal::scl_output_config& output) const
{
    const auto display = std::dynamic_pointer_cast<hal::hal_display>(
        m_pipeline->get_node(hal::HW_TYPE_LINUX_FB, kDisplayId));
    if (!display) { return hal::CONTROL_INVALID_STATE; }
    return buildPreviewOutputConfig(*display, source, output);
}
int camera_service::restoreRecordingResources(const recording_config& config, const hal::sensor_mode* source)
{
    m_recording_config = config;
    const int status = prepareRecordingPipeline(config, source);
    if (status == hal::CONTROL_OK) { m_recording_prepared = true; }
    return status;
}
int camera_service::restoreRecordingOutput(const hal::sensor_mode& source, const recording_config& config,
    const hal::scl_output_config& output)
{
    return reconfigureRecordingSource(source, nullptr, &config, &output);
}
void camera_service::completeRecordingRestore(const std::optional<recording_request>& request)
{
    m_recording_request = request;
    m_recording_failed = false;
    return;
}
void camera_service::resumeAutomaticPreview()
{
    m_preview_reconfiguration_error = hal::CONTROL_OK;
    return;
}
}

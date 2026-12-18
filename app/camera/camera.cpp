#include "camera.h"
#include "hal/hal_node_factory.h"
#include "hal/hal_pipeline.h"
#include "hal/hal_linux_fb.h"
#include "utils/logging.h"
#include "utils/reconfiguration_timing.h"
#include "sensor_mode_selection.h"
#include "recording_selection.h"
#include "hal/hal_scl.h"
#include "hal/hal_bitstream_sink.h"
#include <cerrno>
#include <ctime>
#include <algorithm>
#include <numeric>
#include <limits>
#include <sys/stat.h>

namespace sx_app {

namespace {
// app 的逻辑端口分配；配置、媒体查询与连接必须使用同一编号。
constexpr std::uint32_t kPreviewSclOutputPort = 1;
constexpr std::uint32_t kRecordingSclOutputPort = 0;
constexpr hal::node_id kSensorId = hal::kDefaultNodeId;
constexpr hal::node_id kIspId = hal::kDefaultNodeId;
constexpr hal::node_id kPreviewSclId = 0;
constexpr hal::node_id kRecordingSclId = 1;
constexpr std::uint32_t kPreviewIspOutputPort = 0;
constexpr std::uint32_t kRecordingIspOutputPort = 1;
constexpr hal::node_id kDisplayId = hal::kDefaultNodeId;
constexpr hal::node_id kRecordingEncoderId = hal::kDefaultNodeId;
constexpr hal::node_id kRecordingFileId = hal::kDefaultNodeId;
constexpr hal::sensor_mode kInitialRecordingSensorMode{3840, 2160, 30, 1};
bool sameEncoding(const hal::venc_config& a, const hal::venc_config& b);
}

camera::camera(hal::node_factory& factory) : m_factory(factory) {}

camera::~camera()
{
    // 正常路径显式调用 deinit，以便调用方处理错误；析构只尽力回收。
    if (deinit() != 0) {
        SV_LOG_ERROR("camera", "Camera destructor: cleanup failed");
    }
}

camera_status camera::getStatus() const
{
    camera_status state;
    state.uvc_restore_pending = bool(m_uvc_preparation_snapshot) || m_uvc_preview_restore_pending;
    if (m_uvc_stream_resources_ready) { state.uvc = m_uvc_config; }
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
    const auto uvc = m_pipeline->get_feature_status("uvc");
    state.uvc_stream_resources_ready = m_uvc_stream_resources_ready && uvc.prepared;
    state.uvc_running = uvc.running;
    state.uvc_resources_present = uvc.exists;
    state.uvc_runtime_active = uvc.runtime_active;
    state.uvc_cleanup_status = uvc.cleanup_status;
    state.uvc_cleanup_required = uvc.exists && (!state.uvc_stream_resources_ready ||
        m_uvc_failed || uvc.runtime_failed || uvc.cleanup_status != hal::CONTROL_OK);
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
int camera::init() { return preparePreview(); }
int camera::start() { return startPreview(); }
int camera::stop()
{
    const int restored = restorePreviewPreparation();
    if (restored != hal::CONTROL_OK) { return restored; }
    if (m_pipeline && m_pipeline->reconfiguration_status() != hal::CONTROL_OK) {
        const int recovered = retryPreviewReconfiguration();
        if (recovered != hal::CONTROL_OK) { return recovered; }
    }
    const int uvc = stopUvc();
    const int recording = stopRecording();
    const int preview = stopPreview();
    return uvc != 0 ? uvc : recording != 0 ? recording : preview;
}
int camera::deinit()
{
    // 所有功能先停流，再逐个撤回资源；不因首个错误跳过另一功能停止。
    const int stopped = stop();
    if (stopped != 0) { return stopped; }
    const int uvc = releaseUvcStream();
    if (uvc != 0) { return uvc; }
    const int recording = releaseRecording();
    const int preview = releasePreview();
    if (recording != 0 || preview != 0) { return recording != 0 ? recording : preview; }
    if (!m_pipeline) { return hal::CONTROL_OK; }
    const int result = m_pipeline->deinit();
    if (result == 0) { m_pipeline.reset(); }
    return result;
}

int camera::ensurePipeline()
{
    if (m_pipeline) { return hal::CONTROL_OK; }
    m_pipeline = std::make_unique<hal::pipeline>(m_factory.create_pipeline_backend());
    const int status = m_pipeline->init();
    if (status != 0) { m_pipeline.reset(); }
    return status;
}

int camera::preparePreview()
{
    if (m_uvc_preparation_snapshot || m_uvc_preview_restore_pending) { return hal::CONTROL_INVALID_STATE; }
    if (m_preview_preparation_snapshot) { return hal::CONTROL_INVALID_STATE; }
    if (m_preview_prepared) { return hal::CONTROL_OK; }
    if (m_recording_preparation_snapshot) { return hal::CONTROL_INVALID_STATE; }
    const int initialized = ensurePipeline();
    if (initialized != hal::CONTROL_OK) { return initialized; }
    hal::sensor_mode target;
    std::shared_ptr<hal::hal_display> display;
    std::optional<hal::display_rotation> rotation;
    int status = hal::CONTROL_INVALID_STATE;
    try {
        status = selectPreviewPreparation(target, display, rotation);
        if (status == hal::CONTROL_OK) { status = coordinatePreviewPreparation(target); }
        if (status == hal::CONTROL_OK) {
            status = m_pipeline->prepare_feature("preview",
                [this, target, display, rotation](hal::pipeline::resource_request& request) {
                    return preparePreviewResources(request, target, display, rotation);
                });
        }
    } catch (...) { status = hal::CONTROL_INVALID_STATE; }
    if (status != hal::CONTROL_OK) {
        const int restored = restorePreviewPreparation();
        SV_LOG_ERROR("camera", "Camera preparation failed, status=%d, cleanup=%d, source_recovery=%d",
                     status, m_pipeline->feature_cleanup_status("preview"), restored);
        return status;
    }
    // prepare与原有预热重配都完成后才删除用于恢复旧录像意图的记录。
    m_preview_preparation_snapshot.reset();
    m_preview_prepared = true;
    resetDisplayRotationQuery();
    SV_LOG_INFO("camera", "Camera: Sensor -> ISP -> SCL -> fb prepared (not streaming)");
    return hal::CONTROL_OK;
}

int camera::selectPreviewPreparation(hal::sensor_mode& target, std::shared_ptr<hal::hal_display>& display,
    std::optional<hal::display_rotation>& selected_rotation)
{
    target = kInitialRecordingSensorMode;
    if (uvcOwnsResources()) {
        const auto existing = std::dynamic_pointer_cast<hal::hal_sensor>(
            m_pipeline->get_node(hal::HW_TYPE_SENSOR, kSensorId));
        if (!existing) { return hal::CONTROL_INVALID_STATE; }
        const int queried = existing->get_mode(target);
        if (queried != hal::CONTROL_OK) { return queried; }
        const auto created = m_factory.create_hal_adaptor(hal::HW_TYPE_LINUX_FB, kDisplayId);
        if (created.status != hal::CONTROL_OK) { return created.status; }
        display = std::dynamic_pointer_cast<hal::hal_display>(created.value);
        return display ? hal::CONTROL_OK : hal::CONTROL_UNSUPPORTED;
    }
    auto sensor = std::dynamic_pointer_cast<hal::hal_sensor>(m_pipeline->get_node(hal::HW_TYPE_SENSOR, kSensorId));
    if (!sensor) {
        const auto created = m_factory.create_hal_adaptor(hal::HW_TYPE_SENSOR, kSensorId);
        if (created.status != hal::CONTROL_OK) { return created.status; }
        sensor = std::dynamic_pointer_cast<hal::hal_sensor>(created.value);
        if (!sensor) { return hal::CONTROL_UNSUPPORTED; }
    }
    const auto created = m_factory.create_hal_adaptor(hal::HW_TYPE_LINUX_FB, kDisplayId);
    if (created.status != hal::CONTROL_OK) { return created.status; }
    display = std::dynamic_pointer_cast<hal::hal_display>(created.value);
    if (!display) { return hal::CONTROL_UNSUPPORTED; }
    hal::display_rotation rotation;
    auto status = display->get_rotation(rotation);
    if (status == hal::CONTROL_UNSUPPORTED) {
        // 无方向能力时，已有源保持其方向；无源沿用初始横向诉求。
        const auto existing = std::dynamic_pointer_cast<hal::hal_sensor>(m_pipeline->get_node(hal::HW_TYPE_SENSOR, kSensorId));
        if (existing) { return existing->get_mode(target); }
        return hal::CONTROL_OK;
    }
    if (status != hal::CONTROL_OK) { return status; }
    selected_rotation = rotation;
    std::vector<hal::sensor_mode> modes;
    status = sensor->get_supported_modes(modes);
    if (status != hal::CONTROL_OK) { return status; }
    const bool landscape = rotation == hal::display_rotation::ROTATION_90 || rotation == hal::display_rotation::ROTATION_270;
    return select_adaptive_sensor_mode(modes, landscape, kInitialRecordingSensorMode.fps_num,
                                      kInitialRecordingSensorMode.fps_den, target);
}

int camera::coordinatePreviewPreparation(const hal::sensor_mode& target)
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

int camera::reconfigureRecordingSource(const hal::sensor_mode& target, const recording_request* request,
    const recording_config* exact_config, const hal::scl_output_config* exact_output)
{
    const auto sensor = std::dynamic_pointer_cast<hal::hal_sensor>(m_pipeline->get_node(hal::HW_TYPE_SENSOR, kSensorId));
    const auto isp = m_pipeline->get_node(hal::HW_TYPE_ISP, kIspId);
    if (!sensor || !isp) { return hal::CONTROL_INVALID_STATE; }
    hal::sensor_mode previous;
    int status = sensor->get_mode(previous);
    if (status != hal::CONTROL_OK) { return status; }
    hal::pipeline::reconfiguration_plan plan;
    plan.changes.push_back({
        [sensor, isp, target] { return configurePreviewSource(sensor, isp, target); },
        [sensor, isp, previous] { return configurePreviewSource(sensor, isp, previous); }});
    recording_config next;
    status = appendRecordingReconfiguration(target, plan, next, request, exact_config, exact_output);
    if (status != hal::CONTROL_OK) { return status; }
    status = m_pipeline->reconfigure_features(std::move(plan));
    if (status == hal::CONTROL_OK) { m_recording_config = next; }
    return status;
}

int camera::restorePreviewPreparation()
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

std::int8_t camera::acquireCameraNode(hal::pipeline::resource_request& request,
                                     hal::HW_TYPE type, hal::node_id id)
{
    // 回调只转发具名工厂接口；复用已有节点时不会再次创建。
    return request.acquire_node(type, id, [this, type, id] {
        return m_factory.create_hal_adaptor(type, id);
    });
}

hal::node_creation_result camera::createCameraSensor(const hal::sensor_mode& target)
{
    auto created = m_factory.create_hal_adaptor(hal::HW_TYPE_SENSOR, kSensorId);
    if (created.status != 0) { return created; }
    auto sensor = std::dynamic_pointer_cast<hal::hal_sensor>(created.value);
    if (!sensor) { return {hal::CONTROL_UNSUPPORTED, nullptr}; }
    std::vector<hal::sensor_mode> modes;
    auto status = sensor->get_supported_modes(modes);
    hal::sensor_mode selected;
    if (status == 0) { status = select_sensor_mode(modes, target, selected); }
    if (status == 0) { status = sensor->set_mode(selected); }
    if (status != 0) {
        SV_LOG_ERROR("camera", "Camera: Sensor mode selection failed, status=%d", status);
        return {status, nullptr};
    }
    SV_LOG_INFO("camera", "Camera: Sensor mode selected %ux%u, fps=%u/%u",
         selected.width, selected.height, selected.fps_num, selected.fps_den);
    return {hal::CONTROL_OK, sensor};
}

std::int8_t camera::acquireCameraSensor(hal::pipeline::resource_request& request,
                                      const hal::sensor_mode& target)
{
    const auto status = request.acquire_node(hal::HW_TYPE_SENSOR, kSensorId, [this, target] { return createCameraSensor(target); });
    if (status != 0) { return status; }
    auto sensor = std::dynamic_pointer_cast<hal::hal_sensor>(m_pipeline->get_node(hal::HW_TYPE_SENSOR, kSensorId));
    if (!sensor) { return hal::CONTROL_UNSUPPORTED; }
    hal::sensor_mode current;
    const auto query = sensor->get_mode(current);
    if (query != 0) { return static_cast<std::int8_t>(query); }
    // 复用时只检查，绝不修改其他功能已经使用的公共源。
    return sensor_mode_covers(current, target) ?
        hal::CONTROL_OK : hal::CONTROL_UNSUPPORTED;
}

std::int8_t camera::preparePreviewResources(hal::pipeline::resource_request& request,
    const hal::sensor_mode& target, const std::shared_ptr<hal::hal_display>& display,
    const std::optional<hal::display_rotation>& rotation)
{
    // 先初始化 Sensor，再初始化 ISP；连接上游后，下游才能取得媒体信息。
    // 预览业务决定目标模式；创建及复用检查只执行调用方的要求。
    auto status = acquireCameraSensor(request, target);
    if (status != 0) { return status; }
    status = acquireCameraNode(request, hal::HW_TYPE_ISP, kIspId);
    if (status != 0) { return status; }
    status = request.connect(hal::HW_TYPE_SENSOR, kSensorId, 0, hal::HW_TYPE_ISP, kIspId, 0);
    if (status != 0) { return status; }
    status = acquireCameraNode(request, hal::HW_TYPE_SCL, kPreviewSclId);
    if (status != 0) { return status; }
    status = request.connect(hal::HW_TYPE_ISP, kIspId, kPreviewIspOutputPort, hal::HW_TYPE_SCL, kPreviewSclId, 0);
    if (status != 0) { return status; }
    // 此时SCL输入已就绪，按真正的目标比例计算显示尺寸，不等下一次轮询。
    hal::scl_output_config output = m_preview_output;
    const auto geometry = buildPreviewOutputConfig(*display, target, output);
    if (geometry != hal::CONTROL_OK && geometry != hal::CONTROL_UNSUPPORTED) {
        return static_cast<std::int8_t>(geometry);
    }
    // 方向和建议尺寸可能来自两次驱动读取；变化时撤回本次准备及录像预热重配。
    if (rotation) {
        hal::display_rotation confirmed;
        const auto queried = display->get_rotation(confirmed);
        if (queried != hal::CONTROL_OK) { return static_cast<std::int8_t>(queried); }
        if (confirmed != *rotation) { return hal::CONTROL_WOULD_BLOCK; }
    }
    const int configured = configureSclOutputPort(request, kPreviewSclId, kPreviewSclOutputPort, output);
    if (configured != hal::CONTROL_OK) { return static_cast<std::int8_t>(configured); }
    status = request.acquire_node(hal::HW_TYPE_LINUX_FB, kDisplayId,
        [display] { return hal::node_creation_result{hal::CONTROL_OK, display}; });
    if (status != 0) { return status; }
    if (!std::dynamic_pointer_cast<hal::hal_linux_fb>(m_pipeline->get_node(hal::HW_TYPE_LINUX_FB, kDisplayId))) {
        return hal::CONTROL_UNSUPPORTED;
    }
    if (rotation) {
        const auto presented = display->set_presentation_rotation(*rotation);
        if (presented != hal::CONTROL_OK && presented != hal::CONTROL_UNSUPPORTED) {
            return static_cast<std::int8_t>(presented);
        }
    }
    status = request.connect(hal::HW_TYPE_SCL, kPreviewSclId, kPreviewSclOutputPort, hal::HW_TYPE_LINUX_FB, kDisplayId, 0);
    if (status == hal::CONTROL_OK) { m_preview_output = output; }
    return status;
}

int camera::releasePreview()
{
    if (m_uvc_preparation_snapshot || m_uvc_preview_restore_pending) { return hal::CONTROL_INVALID_STATE; }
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

void camera::resetDisplayRotationQuery()
{
    m_display_rotation_unsupported = false;
    m_display_rotation_known = false;
    m_display_rotation = hal::display_rotation::ROTATION_0;
    m_display_rotation_query_status = hal::CONTROL_OK;
    m_preview_reconfiguration_error = hal::CONTROL_OK;
    return;
}

int camera::pollDisplayRotation()
{
    if (m_uvc_preparation_snapshot || m_uvc_preview_restore_pending) { return hal::CONTROL_INVALID_STATE; }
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
    if (uvcOwnsResources() || m_recording_running || m_recording_failed) {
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

int camera::buildPreviewOutputConfig(const hal::hal_display& display,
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
    if (!area.width || !area.height || !caps.width_alignment || !caps.height_alignment) {
        return hal::CONTROL_INVALID_STATE;
    }
    // 按源的实际输出比例内接显示区域，不能只因屏幕方向变化交换缩放宽高。
    if (!source.width || !source.height) { return hal::CONTROL_INVALID_ARGUMENT; }
    const std::uint64_t aspect_width = source.width;
    const std::uint64_t aspect_height = source.height;
    std::uint64_t width = std::min(area.width, caps.max_width);
    std::uint64_t height = std::min(area.height, caps.max_height);
    if (width * aspect_height <= height * aspect_width) { height = width * aspect_height / aspect_width; }
    else { width = height * aspect_width / aspect_height; }
    // NV12 和 SCL 的要求均须满足，以 64 位计算避免对齐值相乘溢出。
    constexpr std::uint64_t kNv12Alignment = 2;
    const auto width_alignment = std::lcm(std::uint64_t(caps.width_alignment), kNv12Alignment);
    const auto height_alignment = std::lcm(std::uint64_t(caps.height_alignment), kNv12Alignment);
    width -= width % width_alignment;
    height -= height % height_alignment;
    if (!width || !height || width < caps.min_width || height < caps.min_height) {
        return hal::CONTROL_INVALID_ARGUMENT;
    }
    config = {true, {}, static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height)};
    return hal::CONTROL_OK;
}

int camera::selectPreviewSensorMode(hal::display_rotation rotation, hal::sensor_mode& selected) const
{
    const auto sensor = std::dynamic_pointer_cast<hal::hal_sensor>(
        m_pipeline->get_node(hal::HW_TYPE_SENSOR, kSensorId));
    if (!sensor) { return hal::CONTROL_INVALID_STATE; }
    hal::sensor_mode current;
    auto status = sensor->get_mode(current);
    if (status != hal::CONTROL_OK) { return status; }
    // 录像运行时保持实际模式；停止后的预热资源可参加同一重配计划。
    if (uvcOwnsResources() || m_recording_running || m_recording_failed) {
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

std::int8_t camera::configurePreviewSource(const std::shared_ptr<hal::hal_sensor>& sensor,
                                          const std::shared_ptr<hal::node>& isp,
                                          const hal::sensor_mode& mode)
{
    // 此时所有连接已经解除、IQ线程已停止；保留ISP通道与已加载的IQ。
    // 输入规格通过重新绑定刷新，平台相关校正在实际输入连接完成后执行。
    if (!isp) { return hal::CONTROL_INVALID_STATE; }
    sv_utils::reconfiguration_timing timing("sensor_set_mode");
    return static_cast<std::int8_t>(timing.finish(sensor->set_mode(mode)));
}

std::int8_t camera::applyPreviewOutput(const std::shared_ptr<hal::hal_scl>& scl,
                                      const hal::sensor_mode& source,
                                      const hal::scl_output_config& config)
{
    const auto input = scl->get_inport(0);
    if (!input) { return hal::CONTROL_INVALID_STATE; }
    hal::media_info actual;
    const auto status = input->get_media_info(actual);
    if (status != hal::CONTROL_OK) { return static_cast<std::int8_t>(status); }
    // Sensor输出与VIF ROI有区别，先核对重连后的真正输入，不能按错误比例缩放。
    if (!actual.width || !actual.height ||
        std::uint64_t(actual.width) * source.height != std::uint64_t(actual.height) * source.width) {
        return hal::CONTROL_UNSUPPORTED;
    }
    return applySclOutputPortConfig(scl, kPreviewSclOutputPort, config);
}

int camera::reconfigurePreview(const hal::scl_output_config& config, const hal::sensor_mode& mode)
{
    if (!m_preview_prepared || !m_pipeline || !m_preview_release_config) {
        return hal::CONTROL_INVALID_STATE;
    }
    // 正在录像或待清理时不得暂停公共源；未运行的预热资源可一起重配。
    if (m_recording_running || m_recording_failed) {
        return hal::CONTROL_WOULD_BLOCK;
    }
    const auto scl = std::dynamic_pointer_cast<hal::hal_scl>(
        m_pipeline->get_node(hal::HW_TYPE_SCL, kPreviewSclId));
    if (!scl) { return hal::CONTROL_INVALID_STATE; }
    hal::scl_output_config original;
    const int queried = scl->get_output_config(kPreviewSclOutputPort, original);
    if (queried != hal::CONTROL_OK) { return queried; }
    const auto sensor = std::dynamic_pointer_cast<hal::hal_sensor>(
        m_pipeline->get_node(hal::HW_TYPE_SENSOR, kSensorId));
    const auto isp = m_pipeline->get_node(hal::HW_TYPE_ISP, kIspId);
    if (!sensor || !isp) { return hal::CONTROL_INVALID_STATE; }
    hal::sensor_mode original_mode;
    const int mode_status = sensor->get_mode(original_mode);
    if (mode_status != hal::CONTROL_OK) { return mode_status; }
    const auto release_config = *m_preview_release_config;
    hal::pipeline::reconfiguration_plan plan;
    plan.features = {"preview"};
    if (mode.width != original_mode.width || mode.height != original_mode.height ||
        std::uint64_t(mode.fps_num) * original_mode.fps_den !=
        std::uint64_t(original_mode.fps_num) * mode.fps_den) {
        plan.changes.push_back({
            [sensor, isp, mode] { return configurePreviewSource(sensor, isp, mode); },
            [sensor, isp, original_mode] { return configurePreviewSource(sensor, isp, original_mode); }});
    }
    plan.input_ready.push_back({hal::make_node_name(hal::HW_TYPE_SCL, kPreviewSclId),
        [scl, config, mode] { return applyPreviewOutput(scl, mode, config); },
        // 恢复已知旧配置不套用目标模式的新校验，否则旧 ROI/OutSize 差异
        // 会导致原先可用的链路也无法恢复。
        [scl, original] { return applySclOutputPortConfig(scl, kPreviewSclOutputPort, original); }});
    // 未来 release 仍回到本次资源准备之前的基线；不可误用当前配置当释放基线。
    plan.cleanups.push_back({"preview", makeSclOutputConfigKey(kPreviewSclId, kPreviewSclOutputPort),
        [this, scl, release_config] {
            return restoreSclOutputPortConfig(scl, kPreviewSclId, kPreviewSclOutputPort, release_config);
        }});
    recording_config next_recording = m_recording_config;
    if (m_recording_prepared) {
        const int selected = appendRecordingReconfiguration(mode, plan, next_recording);
        if (selected != hal::CONTROL_OK) { return selected; }
    }
    const int status = m_pipeline->reconfigure_features(std::move(plan));
    if (status == hal::CONTROL_OK) {
        m_preview_output = config;
        if (m_recording_prepared) { m_recording_config = next_recording; }
        SV_LOG_INFO("camera", "Camera: preview resized to %ux%u (nodes retained)", config.width, config.height);
    } else if (status != hal::CONTROL_WOULD_BLOCK && status != hal::CONTROL_RESOURCE_BUSY) {
        m_preview_reconfiguration_error = status;
        SV_LOG_ERROR("camera", "Camera: preview reconfiguration failed, status=%d, recovery=%d; automatic resizing suspended",
             status, m_pipeline->reconfiguration_status());
    }
    return status;
}

std::int8_t camera::reconfigureRecordingEncoder(const std::shared_ptr<hal::hal_venc>& encoder,
                                                const hal::venc_config& config)
{
    sv_utils::reconfiguration_timing timing("recording_encoder_total");
    std::int8_t status;
    {
        sv_utils::reconfiguration_timing stage("recording_encoder_deinit");
        status = static_cast<std::int8_t>(stage.finish(encoder->deinit()));
    }
    if (status != hal::CONTROL_OK) { return static_cast<std::int8_t>(timing.finish(status)); }
    {
        sv_utils::reconfiguration_timing stage("recording_encoder_set_config");
        status = static_cast<std::int8_t>(stage.finish(encoder->set_config(config)));
    }
    if (status != hal::CONTROL_OK) { return static_cast<std::int8_t>(timing.finish(status)); }
    {
        sv_utils::reconfiguration_timing stage("recording_encoder_init");
        status = static_cast<std::int8_t>(stage.finish(encoder->init()));
    }
    return static_cast<std::int8_t>(timing.finish(status));
}

std::int8_t camera::applyRecordingSclOutput(const std::shared_ptr<hal::hal_scl>& scl,
                                           const hal::sensor_mode& source,
                                           const hal::venc_config& config)
{
    const auto input = scl->get_inport(0);
    if (!input) { return hal::CONTROL_INVALID_STATE; }
    hal::media_info actual;
    const auto status = input->get_media_info(actual);
    if (status != hal::CONTROL_OK) { return static_cast<std::int8_t>(status); }
    if (!actual.width || !actual.height || !actual.fps_num || !actual.fps_den ||
        std::uint64_t(actual.width) * source.height != std::uint64_t(actual.height) * source.width ||
        std::uint64_t(actual.width) * config.height != std::uint64_t(actual.height) * config.width ||
        std::uint64_t(actual.fps_num) * config.fps_den < std::uint64_t(config.fps_num) * actual.fps_den) {
        return hal::CONTROL_UNSUPPORTED;
    }
    return applySclOutputPortConfig(scl, kRecordingSclOutputPort,
                                   {true, {}, config.width, config.height});
}

int camera::appendRecordingReconfiguration(const hal::sensor_mode& mode,
                                            hal::pipeline::reconfiguration_plan& plan,
                                            recording_config& selected,
                                            const recording_request* request_override,
                                            const recording_config* exact_config,
                                            const hal::scl_output_config* exact_output)
{
    if (!m_recording_prepared || m_recording_running || m_recording_failed || !m_recording_release_config) {
        return hal::CONTROL_INVALID_STATE;
    }
    const auto encoder = std::dynamic_pointer_cast<hal::hal_venc>(
        m_pipeline->get_node(hal::HW_TYPE_VENC, kRecordingEncoderId));
    const auto scl = std::dynamic_pointer_cast<hal::hal_scl>(
        m_pipeline->get_node(hal::HW_TYPE_SCL, kRecordingSclId));
    if (!encoder || !scl) { return hal::CONTROL_INVALID_STATE; }
    // 旧具体参数入口等同于显式尺寸和码率，不擅自交换用户指定的宽高。
    recording_request request;
    if (m_recording_request) { request = *m_recording_request; }
    else {
        request.size_selection = recording_size_selection::explicit_size;
        request.bitrate_selection = recording_bitrate_selection::explicit_bitrate;
        request.encoder = m_recording_config.encoder;
    }
    if (request_override) { request = *request_override; }
    recording_selection_context context;
    context.sensor = mode;
    context.direction = mode.width > mode.height ? recording_direction::landscape : recording_direction::portrait;
    auto status = scl->get_output_capabilities(kRecordingSclOutputPort, context.scl_capabilities);
    if (status != hal::CONTROL_OK) { return status; }
    resolved_recording_config resolved;
    const auto sensor = std::dynamic_pointer_cast<hal::hal_sensor>(
        m_pipeline->get_node(hal::HW_TYPE_SENSOR, kSensorId));
    if (!sensor) { return hal::CONTROL_INVALID_STATE; }
    hal::sensor_mode current_mode;
    status = sensor->get_mode(current_mode);
    if (status != hal::CONTROL_OK) { return status; }
    const bool source_changed = current_mode.width != mode.width || current_mode.height != mode.height ||
        std::uint64_t(current_mode.fps_num) * mode.fps_den != std::uint64_t(mode.fps_num) * current_mode.fps_den;
    if (exact_config) { resolved.config = *exact_config; }
    else if (!request_override && !m_recording_request && !source_changed) {
        // 旧入口可能接受列表外硬件合法参数，仅调整显示不改变其既有承诺。
        resolved.config = m_recording_config;
    } else {
        std::vector<hal::venc_profile> candidates;
        status = encoder->get_supported_profiles(candidates);
        if (status != hal::CONTROL_OK) { return status; }
        status = select_recording_config(request, context, candidates, resolved);
        if (status != hal::CONTROL_OK) { return status; }
    }
    hal::scl_output_config previous_output;
    status = scl->get_output_config(kRecordingSclOutputPort, previous_output);
    if (status != hal::CONTROL_OK) { return status; }
    const auto previous_encoder = m_recording_config.encoder;
    const auto next_encoder = resolved.config.encoder;
    const auto next_output = exact_output ? *exact_output : hal::scl_output_config{true, {}, next_encoder.width, next_encoder.height};
    const bool restoring_exact = exact_output != nullptr;
    const auto release_config = *m_recording_release_config;
    plan.features.push_back("recording");
    if (source_changed || !sameEncoding(previous_encoder, next_encoder)) {
        plan.changes.push_back({
            [encoder, next_encoder] { return reconfigureRecordingEncoder(encoder, next_encoder); },
            [encoder, previous_encoder] { return reconfigureRecordingEncoder(encoder, previous_encoder); }});
    }
    plan.input_ready.push_back({hal::make_node_name(hal::HW_TYPE_SCL, kRecordingSclId),
        [scl, mode, next_encoder, next_output, restoring_exact] {
            return restoring_exact ? applySclOutputPortConfig(scl, kRecordingSclOutputPort, next_output)
                                   : applyRecordingSclOutput(scl, mode, next_encoder);
        },
        [scl, previous_output] { return applySclOutputPortConfig(scl, kRecordingSclOutputPort, previous_output); }});
    plan.cleanups.push_back({"recording", makeSclOutputConfigKey(kRecordingSclId, kRecordingSclOutputPort),
        [this, scl, release_config] {
            return restoreSclOutputPortConfig(scl, kRecordingSclId, kRecordingSclOutputPort, release_config);
        }});
    selected = resolved.config;
    return hal::CONTROL_OK;
}

int camera::retryPreviewReconfiguration()
{
    if (m_uvc_preparation_snapshot || m_uvc_preview_restore_pending) { return releaseUvcStream(); }
    if (uvcOwnsResources()) { return hal::CONTROL_WOULD_BLOCK; }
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

int camera::startPreview()
{
    if (m_uvc_preparation_snapshot || m_uvc_preview_restore_pending) { return hal::CONTROL_INVALID_STATE; }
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

int camera::stopPreview()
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

int camera::prepareRecording(const recording_config& config)
{
    if (uvcOwnsResources()) { return hal::CONTROL_RESOURCE_BUSY; }
    if (m_preview_preparation_snapshot) { return hal::CONTROL_INVALID_STATE; }
    if (!validRecordingConfig(config.encoder)) { return hal::CONTROL_INVALID_ARGUMENT; }
    if (m_recording_failed) { return hal::CONTROL_INVALID_STATE; }
    if (m_recording_prepared) {
        return sameEncoding(config.encoder, m_recording_config.encoder) ?
            hal::CONTROL_OK : hal::CONTROL_INVALID_STATE;
    }
    const int initialized = ensurePipeline();
    if (initialized != 0) { return initialized; }
    m_recording_config = config;
    const int status = m_pipeline->prepare_feature("recording",
        [this](hal::pipeline::resource_request& request) { return prepareRecordingResources(request); });
    if (status != 0) {
        const int cleanup = m_pipeline->feature_cleanup_status("recording");
        SV_LOG_ERROR("camera", "Camera recording prepare failed, status=%d, cleanup=%d", status, cleanup);
        return status;
    }
    m_recording_prepared = true;
    m_recording_request.reset();
    return hal::CONTROL_OK;
}

int camera::prepareRecording(const recording_request& request)
{
    if (uvcOwnsResources()) { return hal::CONTROL_RESOURCE_BUSY; }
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
    const int initialized = ensurePipeline();
    if (initialized != 0) { return initialized; }
    hal::sensor_mode target;
    const int coordinated = prepareRecordingSource(request, target);
    if (coordinated != hal::CONTROL_OK) {
        const int restored = restoreRecordingPreparation();
        if (restored != hal::CONTROL_OK) { SV_LOG_ERROR("camera", "Camera: preparation source recovery=%d", restored); }
        return coordinated;
    }
    const auto previous = m_recording_config;
    int status = hal::CONTROL_INVALID_STATE;
    try {
        status = m_pipeline->prepare_feature("recording",
            [this, &request, &target](hal::pipeline::resource_request& resources) {
                return prepareRecordingResources(resources, &request, &target);
            });
    } catch (...) {
        // pipeline 已尝试撤回本次申请；沿用同一失败路径恢复 camera 配置和源快照。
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
    m_recording_request = request;
    m_recording_prepared = true;
    m_recording_preparation_snapshot.reset();
    return hal::CONTROL_OK;
}

int camera::prepareRecordingSource(const recording_request& request, hal::sensor_mode& target)
{
    auto sensor = std::dynamic_pointer_cast<hal::hal_sensor>(
        m_pipeline->get_node(hal::HW_TYPE_SENSOR, kSensorId));
    const bool source_exists = bool(sensor);
    if (!sensor) {
        const auto created = m_factory.create_hal_adaptor(hal::HW_TYPE_SENSOR, kSensorId);
        if (created.status != hal::CONTROL_OK) { return created.status; }
        sensor = std::dynamic_pointer_cast<hal::hal_sensor>(created.value);
        if (!sensor) { return hal::CONTROL_UNSUPPORTED; }
    }
    hal::sensor_mode current = kInitialRecordingSensorMode;
    if (source_exists) {
        const int status = sensor->get_mode(current);
        if (status != hal::CONTROL_OK) { return status; }
    }
    auto display = std::dynamic_pointer_cast<hal::hal_display>(
        m_pipeline->get_node(hal::HW_TYPE_LINUX_FB, kDisplayId));
    if (!display) {
        const auto created = m_factory.create_hal_adaptor(hal::HW_TYPE_LINUX_FB, kDisplayId);
        if (created.status != hal::CONTROL_OK && created.status != hal::CONTROL_UNSUPPORTED) { return created.status; }
        display = std::dynamic_pointer_cast<hal::hal_display>(created.value);
    }
    bool landscape = current.width > current.height;
    if (display) {
        hal::display_rotation rotation;
        const int status = display->get_rotation(rotation);
        if (status == hal::CONTROL_OK) {
            landscape = rotation == hal::display_rotation::ROTATION_90 || rotation == hal::display_rotation::ROTATION_270;
        } else if (status != hal::CONTROL_UNSUPPORTED) { return status; }
    }
    // 显式方向冲突在改变公共源之前拒绝。
    if (request.size_selection == recording_size_selection::explicit_size &&
        (landscape ? request.encoder.width <= request.encoder.height : request.encoder.height <= request.encoder.width)) {
        return hal::CONTROL_INVALID_ARGUMENT;
    }
    std::vector<hal::sensor_mode> modes;
    auto status = sensor->get_supported_modes(modes);
    if (status != hal::CONTROL_OK) { return status; }
    status = select_adaptive_sensor_mode(modes, landscape, request.encoder.fps_num, request.encoder.fps_den, target);
    if (status != hal::CONTROL_OK) { return status; }
    // 能力查询不分配编码资源；先排除列表外/格式/帧率请求，再调整预览源。
    const auto created = m_factory.create_hal_adaptor(hal::HW_TYPE_VENC, kRecordingEncoderId);
    if (created.status != hal::CONTROL_OK) { return created.status; }
    const auto encoder = std::dynamic_pointer_cast<hal::hal_venc>(created.value);
    if (!encoder) { return hal::CONTROL_UNSUPPORTED; }
    std::vector<hal::venc_profile> profiles;
    status = encoder->get_supported_profiles(profiles);
    if (status != hal::CONTROL_OK) { return status; }
    const auto& config = request.encoder;
    bool candidate_found = false;
    for (const auto& profile : profiles) {
        if (profile.codec != config.codec || !profile.width || !profile.height || !profile.fps_num || !profile.fps_den ||
            std::uint64_t(profile.fps_num) * config.fps_den != std::uint64_t(config.fps_num) * profile.fps_den ||
            std::uint64_t(profile.width) * target.height != std::uint64_t(profile.height) * target.width ||
            profile.width > target.width || profile.height > target.height ||
            (request.bitrate_selection == recording_bitrate_selection::recommended && !profile.recommended_bitrate_bps) ||
            (request.size_selection == recording_size_selection::explicit_size &&
             (profile.width != config.width || profile.height != config.height))) { continue; }
        candidate_found = true; break;
    }
    if (!candidate_found) { return hal::CONTROL_UNSUPPORTED; }
    const bool changed = current.width != target.width || current.height != target.height ||
        std::uint64_t(current.fps_num) * target.fps_den != std::uint64_t(target.fps_num) * current.fps_den;
    if (!source_exists || !m_preview_prepared) {
        return source_exists && changed ? hal::CONTROL_RESOURCE_BUSY : hal::CONTROL_OK;
    }
    if (!display) { return changed ? hal::CONTROL_UNSUPPORTED : hal::CONTROL_OK; }
    hal::scl_output_config preview;
    status = buildPreviewOutputConfig(*display, target, preview);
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

int camera::restoreRecordingPreparation()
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

int camera::getRecordingSelection(resolved_recording_config& selection) const
{
    if (m_preview_preparation_snapshot || !m_recording_prepared || !m_recording_request) { return hal::CONTROL_INVALID_STATE; }
    selection = {*m_recording_request, m_recording_config};
    return hal::CONTROL_OK;
}

int camera::queryRecordingCapabilities(const recording_capability_query& query,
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

int camera::resolveRecordingRequest(const recording_request& request, recording_config& config)
{
    const auto sensor = std::dynamic_pointer_cast<hal::hal_sensor>(
        m_pipeline->get_node(hal::HW_TYPE_SENSOR, kSensorId));
    const auto scl = std::dynamic_pointer_cast<hal::hal_scl>(
        m_pipeline->get_node(hal::HW_TYPE_SCL, kRecordingSclId));
    if (!sensor || !scl) { return hal::CONTROL_INVALID_STATE; }
    recording_selection_context context;
    auto status = sensor->get_mode(context.sensor);
    if (status != 0) { return status; }
    status = scl->get_output_capabilities(kRecordingSclOutputPort, context.scl_capabilities);
    if (status != 0) { return status; }
    context.direction = context.sensor.width > context.sensor.height
        ? recording_direction::landscape : recording_direction::portrait;
    auto display = std::dynamic_pointer_cast<hal::hal_display>(
        m_pipeline->get_node(hal::HW_TYPE_LINUX_FB, kDisplayId));
    if (!display) {
        const auto created = m_factory.create_hal_adaptor(hal::HW_TYPE_LINUX_FB, kDisplayId);
        if (created.status != hal::CONTROL_OK && created.status != hal::CONTROL_UNSUPPORTED) {
            return created.status;
        }
        display = std::dynamic_pointer_cast<hal::hal_display>(created.value);
    }
    if (display) {
        hal::display_rotation rotation;
        status = display->get_rotation(rotation);
        if (status == hal::CONTROL_OK) {
            context.direction = rotation == hal::display_rotation::ROTATION_90 ||
                rotation == hal::display_rotation::ROTATION_270
                ? recording_direction::landscape : recording_direction::portrait;
        } else if (status != hal::CONTROL_UNSUPPORTED) { return status; }
    }
    const auto created = m_factory.create_hal_adaptor(hal::HW_TYPE_VENC, kRecordingEncoderId);
    if (created.status != 0) { return created.status; }
    const auto encoder = std::dynamic_pointer_cast<hal::hal_venc>(created.value);
    if (!encoder) { return hal::CONTROL_UNSUPPORTED; }
    std::vector<hal::venc_profile> profiles;
    status = encoder->get_supported_profiles(profiles);
    if (status != 0) { return status; }
    resolved_recording_config selected;
    status = select_recording_config(request, context, profiles, selected);
    if (status != 0) { return status; }
    config = selected.config;
    return hal::CONTROL_OK;
}

hal::node_creation_result camera::createRecordingEncoder()
{
    auto created = m_factory.create_hal_adaptor(hal::HW_TYPE_VENC, kRecordingEncoderId);
    if (created.status != 0) { return created; }
    auto encoder = std::dynamic_pointer_cast<hal::hal_venc>(created.value);
    if (!encoder) { return {hal::CONTROL_UNSUPPORTED, nullptr}; }
    // 先读默认配置，再明确写入本次业务选择，不依赖平台默认恰好一致。
    hal::venc_config config;
    auto status = encoder->get_config(config);
    if (status == 0) {
        config = m_recording_config.encoder;
        status = encoder->set_config(config);
    }
    if (status != 0) {
        SV_LOG_ERROR("camera", "Camera: encoder configuration failed, status=%d", status);
        return {status, nullptr};
    }
    return {hal::CONTROL_OK, encoder};
}

int camera::configurePreviewOutput(hal::pipeline::resource_request& request)
{
    // 显示业务决定尺寸；工厂和平台节点不预置预览分辨率。
    return configureSclOutputPort(request, kPreviewSclId, kPreviewSclOutputPort, m_preview_output);
}

int camera::configureRecordingOutput(hal::pipeline::resource_request& request)
{
    const auto& encoder = m_recording_config.encoder;
    const hal::scl_output_config config{true, {}, encoder.width, encoder.height};
    const int status = configureSclOutputPort(request, kRecordingSclId, kRecordingSclOutputPort, config);
    if (status != 0) { return status; }
    auto scl = std::dynamic_pointer_cast<hal::hal_scl>(m_pipeline->get_node(hal::HW_TYPE_SCL, kRecordingSclId));
    return validateRecordingOutput(scl);
}

std::string camera::makeSclOutputConfigKey(hal::node_id id, std::uint32_t port)
{
    // 申请和后续重配使用同一规则，避免各处重复拼写实例和端口号。
    return hal::make_node_name(hal::HW_TYPE_SCL, id) + ".output_" + std::to_string(port);
}

int camera::configureSclOutputPort(hal::pipeline::resource_request& request, hal::node_id id,
                                  std::uint32_t port,
                                  const hal::scl_output_config& config)
{
    auto scl = std::dynamic_pointer_cast<hal::hal_scl>(m_pipeline->get_node(hal::HW_TYPE_SCL, id));
    if (!scl || !scl->get_outport(port)) { return hal::CONTROL_UNSUPPORTED; }
    hal::scl_output_capabilities capabilities;
    int status = scl->get_output_capabilities(port, capabilities);
    if (status != 0) { return status; }
    if (!capabilities.width_alignment || !capabilities.height_alignment ||
        config.width < capabilities.min_width || config.width > capabilities.max_width ||
        config.height < capabilities.min_height || config.height > capabilities.max_height ||
        config.width % capabilities.width_alignment || config.height % capabilities.height_alignment ||
        (!config.use_full_input && !capabilities.supports_crop)) {
        return hal::CONTROL_UNSUPPORTED;
    }
    hal::scl_output_config original;
    status = scl->get_output_config(port, original);
    if (status != 0) { return status; }
    // 即使尺寸等于默认值也显式配置；不依赖默认媒体信息已经写入硬件端口。
    // prepare 失败或 release 时，先拆下游，再恢复该口原配置，最后撤回上游资源。
    const auto configured = request.configure(
        makeSclOutputConfigKey(id, port),
        [scl, port, config] { return applySclOutputPortConfig(scl, port, config); },
        [this, scl, id, port, original] { return restoreSclOutputPortConfig(scl, id, port, original); });
    if (configured == hal::CONTROL_OK && id == kPreviewSclId && port == kPreviewSclOutputPort) {
        m_preview_release_config = original;
    }
    if (configured == hal::CONTROL_OK && id == kRecordingSclId && port == kRecordingSclOutputPort) {
        m_recording_release_config = original;
    }
    return configured;
}

std::int8_t camera::restoreSclOutputPortConfig(const std::shared_ptr<hal::hal_scl>& scl,
                                       hal::node_id id, std::uint32_t port, const hal::scl_output_config& config)
{
    hal::scl_output_capabilities capabilities;
    const auto query = scl->get_output_capabilities(port, capabilities);
    if (query != 0) { return static_cast<std::int8_t>(query); }
    // 未配置输出可能继承超出本口能力的上游尺寸（例如 1080p 口继承 4K）。
    // 最后一个使用者释放后将 deinit 节点，无须重新写入这种无效默认尺寸。
    const bool invalid_size = !capabilities.width_alignment || !capabilities.height_alignment ||
        config.width < capabilities.min_width || config.width > capabilities.max_width ||
        config.height < capabilities.min_height || config.height > capabilities.max_height ||
        config.width % capabilities.width_alignment || config.height % capabilities.height_alignment;
    if (invalid_size) {
        return m_pipeline->node_reference_count(hal::make_node_name(hal::HW_TYPE_SCL, id)) == 1 ?
            hal::CONTROL_OK : hal::CONTROL_UNSUPPORTED;
    }
    const auto status = scl->set_output_config(port, config);
    if (status != 0) { SV_LOG_ERROR("camera", "Camera: restore SCL output[%u] failed, status=%d", port, status); }
    return static_cast<std::int8_t>(status);
}

std::int8_t camera::applySclOutputPortConfig(const std::shared_ptr<hal::hal_scl>& scl,
                                     std::uint32_t port, const hal::scl_output_config& config)
{
    auto status = scl->set_output_config(port, config);
    if (status != 0) { return static_cast<std::int8_t>(status); }
    hal::media_info info;
    status = scl->get_outport(port)->get_media_info(info);
    if (status != 0) { return static_cast<std::int8_t>(status); }
    return info.width == config.width && info.height == config.height ?
        hal::CONTROL_OK : hal::CONTROL_INVALID_STATE;
}

int camera::validateRecordingOutput(const std::shared_ptr<hal::hal_scl>& scl) const
{
    const auto& encoder = m_recording_config.encoder;
    hal::media_info info;
    const auto status = scl->get_outport(kRecordingSclOutputPort)->get_media_info(info);
    if (status != 0) { return status; }
    if (info.width != encoder.width || info.height != encoder.height || !info.fps_num || !info.fps_den ||
        std::uint64_t(info.fps_num) * encoder.fps_den < std::uint64_t(encoder.fps_num) * info.fps_den) {
        return hal::CONTROL_UNSUPPORTED;
    }
    return hal::CONTROL_OK;
}

std::int8_t camera::prepareRecordingResources(hal::pipeline::resource_request& request,
                                            const recording_request* selection_request,
                                            const hal::sensor_mode* source_target)
{
    const auto& config = m_recording_config.encoder;
    hal::sensor_mode target{config.width, config.height, config.fps_num, config.fps_den};
    if (selection_request) {
        // 新请求已在进入资源申请前协调目标；旧入口保留原模式选择行为。
        target = kInitialRecordingSensorMode;
        const auto sensor = std::dynamic_pointer_cast<hal::hal_sensor>(
            m_pipeline->get_node(hal::HW_TYPE_SENSOR, kSensorId));
        if (sensor) {
            const auto queried = sensor->get_mode(target);
            if (queried != 0) { return static_cast<std::int8_t>(queried); }
        }
    }
    if (source_target) { target = *source_target; }
    auto status = acquireCameraSensor(request, target);
    if (status != 0) { return status; }
    status = acquireCameraNode(request, hal::HW_TYPE_ISP, kIspId);
    if (status != 0) { return status; }
    status = request.connect(hal::HW_TYPE_SENSOR, kSensorId, 0, hal::HW_TYPE_ISP, kIspId, 0);
    if (status != 0) { return status; }
    status = acquireCameraNode(request, hal::HW_TYPE_SCL, kRecordingSclId);
    if (status != 0) { return status; }
    status = request.connect(hal::HW_TYPE_ISP, kIspId, kRecordingIspOutputPort, hal::HW_TYPE_SCL, kRecordingSclId, 0);
    if (status != 0) { return status; }
    if (selection_request) {
        const int resolved = resolveRecordingRequest(*selection_request, m_recording_config);
        if (resolved != 0) { return static_cast<std::int8_t>(resolved); }
    }
    const int configured = configureRecordingOutput(request);
    if (configured != 0) { return static_cast<std::int8_t>(configured); }
    status = request.acquire_node(hal::HW_TYPE_VENC, kRecordingEncoderId, [this] { return createRecordingEncoder(); });
    if (status != 0) { return status; }
    auto encoder = std::dynamic_pointer_cast<hal::hal_venc>(m_pipeline->get_node(hal::HW_TYPE_VENC, kRecordingEncoderId));
    if (!encoder) { return hal::CONTROL_UNSUPPORTED; }
    hal::venc_config current;
    const auto queried = encoder->get_config(current);
    if (queried != 0) { return static_cast<std::int8_t>(queried); }
    if (!sameEncoding(current, m_recording_config.encoder)) { return hal::CONTROL_INVALID_STATE; }
    status = request.connect(hal::HW_TYPE_SCL, kRecordingSclId, kRecordingSclOutputPort, hal::HW_TYPE_VENC, kRecordingEncoderId, 0);
    if (status != 0) { return status; }
    status = acquireCameraNode(request, hal::HW_TYPE_BITSTREAM_SINK, kRecordingFileId);
    if (status != 0) { return status; }
    if (!std::dynamic_pointer_cast<hal::hal_bitstream_sink>(m_pipeline->get_node(hal::HW_TYPE_BITSTREAM_SINK, kRecordingFileId))) {
        return hal::CONTROL_UNSUPPORTED;
    }
    return request.connect(hal::HW_TYPE_VENC, kRecordingEncoderId, 0, hal::HW_TYPE_BITSTREAM_SINK, kRecordingFileId, 0);
}

int camera::buildRecordingPath(std::string& path) const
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

int camera::startRecording()
{
    if (uvcOwnsResources()) { return hal::CONTROL_RESOURCE_BUSY; }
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

int camera::stopRecording()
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

int camera::releaseRecording()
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
int camera::queryExposure(hal::exposure_status& value) const
{
    if (!m_pipeline) { return hal::CONTROL_INVALID_STATE; }
    const auto isp = std::dynamic_pointer_cast<hal::hal_isp>(m_pipeline->get_node(hal::HW_TYPE_ISP, kIspId));
    return isp ? isp->query_exposure(value) : hal::CONTROL_INVALID_STATE;
}
int camera::setAutoExposure(bool automatic)
{
    if (!m_pipeline) { return hal::CONTROL_INVALID_STATE; }
    const auto isp = std::dynamic_pointer_cast<hal::hal_isp>(m_pipeline->get_node(hal::HW_TYPE_ISP, kIspId));
    return isp ? isp->set_auto_exposure(automatic) : hal::CONTROL_INVALID_STATE;
}
int camera::setExposureTime(std::uint32_t us)
{
    if (!m_pipeline) { return hal::CONTROL_INVALID_STATE; }
    const auto isp = std::dynamic_pointer_cast<hal::hal_isp>(m_pipeline->get_node(hal::HW_TYPE_ISP, kIspId));
    return isp ? isp->set_exposure_time(us) : hal::CONTROL_INVALID_STATE;
}
}

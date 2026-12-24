#include "hal_pipeline.h"
#include "hal_scl_configuration.h"
#include "utils/reconfiguration_timing.h"
#include <utility>
namespace hal {
namespace {
constexpr node_id kSensorId = 0, kIspId = 0, kPreviewSclId = 0, kRecordingSclId = 1, kRecordingEncoderId = 0;
constexpr std::uint32_t kPreviewSclOutputPort = 1, kRecordingSclOutputPort = 0;
bool same_encoding(const venc_config& a, const venc_config& b)
{
    return a.codec == b.codec && a.width == b.width && a.height == b.height &&
        std::uint64_t(a.fps_num) * b.fps_den == std::uint64_t(b.fps_num) * a.fps_den &&
        a.rate_control == b.rate_control && a.bitrate_bps == b.bitrate_bps && a.gop_frames == b.gop_frames;
}
std::int8_t configure_video_source(const std::shared_ptr<hal::hal_sensor>& sensor,
    const std::shared_ptr<hal::node>& isp,
    const hal::sensor_mode& mode)
{
    // 此时所有连接已经解除、IQ线程已停止；保留ISP通道与已加载的IQ。
    // 输入规格通过重新绑定刷新，平台相关校正在实际输入连接完成后执行。
    if (!isp) { return hal::CONTROL_INVALID_STATE; }
    sv_utils::reconfiguration_timing timing("sensor_set_mode");
    return static_cast<std::int8_t>(timing.finish(sensor->set_mode(mode)));
}

std::int8_t apply_preview_output(const std::shared_ptr<hal::hal_scl>& scl,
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
    return apply_scl_output(scl, kPreviewSclOutputPort, config);
}

std::int8_t reconfigure_recording_encoder(const std::shared_ptr<hal::hal_venc>& encoder,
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

int append_recording_reconfiguration(pipeline& graph, const sensor_mode& mode,
    const recording_reconfiguration_request& intent, pipeline::reconfiguration_plan& plan, venc_config& selected)
{
    const auto state = graph.get_feature_status("recording");
    if (!state.prepared || state.running || state.runtime_failed || state.runtime_active ||
        state.cleanup_status != CONTROL_OK) { return CONTROL_INVALID_STATE; }
    const auto encoder = std::dynamic_pointer_cast<hal::hal_venc>(
        graph.get_node(hal::HW_TYPE_VENC, kRecordingEncoderId));
    const auto scl = std::dynamic_pointer_cast<hal::hal_scl>(
        graph.get_node(hal::HW_TYPE_SCL, kRecordingSclId));
    if (!encoder || !scl) { return hal::CONTROL_INVALID_STATE; }
    // 旧具体参数入口等同于显式尺寸和码率，不擅自交换用户指定的宽高。
    video_encode_request request;
    if (intent.selection) { request = *intent.selection; }
    else {
        request.size_selection = video_size_selection::explicit_size;
        request.bitrate_selection = video_bitrate_selection::explicit_bitrate;
        request.encoder = intent.current;
    }
    if (intent.selection_override) { request = *intent.selection_override; }
    video_selection_context context;
    context.sensor = mode;
    context.direction = mode.width > mode.height ? video_direction::landscape : video_direction::portrait;
    auto status = scl->get_output_capabilities(kRecordingSclOutputPort, context.scl_capabilities);
    if (status != hal::CONTROL_OK) { return status; }
    resolved_video_encoding resolved;
    const auto sensor = std::dynamic_pointer_cast<hal::hal_sensor>(
        graph.get_node(hal::HW_TYPE_SENSOR, kSensorId));
    if (!sensor) { return hal::CONTROL_INVALID_STATE; }
    hal::sensor_mode current_mode;
    status = sensor->get_mode(current_mode);
    if (status != hal::CONTROL_OK) { return status; }
    const bool source_changed = current_mode.width != mode.width || current_mode.height != mode.height ||
        std::uint64_t(current_mode.fps_num) * mode.fps_den != std::uint64_t(mode.fps_num) * current_mode.fps_den;
    if (intent.exact_encoder) { resolved.encoder = *intent.exact_encoder; }
    else if (!intent.selection_override && !intent.selection && !source_changed) {
        // 旧入口可能接受列表外硬件合法参数，仅调整显示不改变其既有承诺。
        resolved.encoder = intent.current;
    } else {
        std::vector<hal::venc_profile> candidates;
        status = encoder->get_supported_profiles(candidates);
        if (status != hal::CONTROL_OK) { return status; }
        status = select_video_encoding(request, context, candidates, resolved);
        if (status != hal::CONTROL_OK) { return status; }
    }
    hal::scl_output_config previous_output;
    status = scl->get_output_config(kRecordingSclOutputPort, previous_output);
    if (status != hal::CONTROL_OK) { return status; }
    const auto previous_encoder = intent.current;
    const auto next_encoder = resolved.encoder;
    const auto next_output = intent.exact_output ? *intent.exact_output : hal::scl_output_config{true, {}, next_encoder.width, next_encoder.height};
    const bool restoring_exact = intent.exact_output.has_value();
    const auto release_config = intent.release_output;
    plan.features.push_back("recording");
    if (source_changed || !same_encoding(previous_encoder, next_encoder)) {
        plan.changes.push_back({
            [encoder, next_encoder] { return reconfigure_recording_encoder(encoder, next_encoder); },
            [encoder, previous_encoder] { return reconfigure_recording_encoder(encoder, previous_encoder); }});
    }
    plan.input_ready.push_back({hal::make_node_name(hal::HW_TYPE_SCL, kRecordingSclId),
        [scl, mode, next_encoder, next_output, restoring_exact] {
            return restoring_exact ? apply_scl_output(scl, kRecordingSclOutputPort, next_output)
                                   : apply_video_encoding_output(scl, 0, kRecordingSclOutputPort, mode, next_encoder);
        },
        [scl, previous_output] { return apply_scl_output(scl, kRecordingSclOutputPort, previous_output); }});
    plan.cleanups.push_back({"recording", scl_output_config_key(kRecordingSclId, kRecordingSclOutputPort),
        [owner = &graph, scl, release_config] {
            return restore_scl_output(*owner, scl, kRecordingSclId, kRecordingSclOutputPort, release_config);
        }});
    selected = resolved.encoder;
    return hal::CONTROL_OK;
}

int build_video_reconfiguration(pipeline& graph, const video_reconfiguration_request& request,
    pipeline::reconfiguration_plan& plan, std::optional<venc_config>& selected)
{
    const auto& mode = request.source;
    if (!mode.width || !mode.height || !mode.fps_num || !mode.fps_den ||
        (!request.preview && !request.recording)) { return CONTROL_INVALID_ARGUMENT; }
    if (request.preview) {
        // 保留预览旧顺序：先查询输出，再读公共源；尚未对硬件执行更改。
        const auto scl = std::dynamic_pointer_cast<hal_scl>(graph.get_node(HW_TYPE_SCL, kPreviewSclId));
        if (!scl) { return CONTROL_INVALID_STATE; }
        scl_output_config original;
        const int queried = scl->get_output_config(kPreviewSclOutputPort, original);
        if (queried != CONTROL_OK) { return queried; }
        const auto sensor = std::dynamic_pointer_cast<hal_sensor>(graph.get_node(HW_TYPE_SENSOR, kSensorId));
        const auto isp = graph.get_node(HW_TYPE_ISP, kIspId);
        if (!sensor || !isp) { return CONTROL_INVALID_STATE; }
        sensor_mode original_mode;
        const int mode_status = sensor->get_mode(original_mode);
        if (mode_status != CONTROL_OK) { return mode_status; }
        const auto config = request.preview->output;
        const auto release_config = request.preview->release_output;
        plan.features = {"preview"};
        if (mode.width != original_mode.width || mode.height != original_mode.height ||
            std::uint64_t(mode.fps_num) * original_mode.fps_den !=
            std::uint64_t(original_mode.fps_num) * mode.fps_den) {
            plan.changes.push_back({
                [sensor, isp, mode] { return configure_video_source(sensor, isp, mode); },
                [sensor, isp, original_mode] { return configure_video_source(sensor, isp, original_mode); }});
        }
        plan.input_ready.push_back({make_node_name(HW_TYPE_SCL, kPreviewSclId),
            [scl, config, mode] { return apply_preview_output(scl, mode, config); },
            // 恢复已知旧输出时不套目标模式校验，保留ROI/OutSize差异的恢复语义。
            [scl, original] { return apply_scl_output(scl, kPreviewSclOutputPort, original); }});
        plan.cleanups.push_back({"preview", scl_output_config_key(kPreviewSclId, kPreviewSclOutputPort),
            [owner = &graph, scl, release_config] {
                return restore_scl_output(*owner, scl, kPreviewSclId, kPreviewSclOutputPort, release_config);
            }});
    } else {
        // 仅录像预热参与时，沿用原先始终提交一次Sensor配置的行为。
        const auto sensor = std::dynamic_pointer_cast<hal_sensor>(graph.get_node(HW_TYPE_SENSOR, kSensorId));
        const auto isp = graph.get_node(HW_TYPE_ISP, kIspId);
        if (!sensor || !isp) { return CONTROL_INVALID_STATE; }
        sensor_mode previous;
        const int status = sensor->get_mode(previous);
        if (status != CONTROL_OK) { return status; }
        plan.changes.push_back({
            [sensor, isp, mode] { return configure_video_source(sensor, isp, mode); },
            [sensor, isp, previous] { return configure_video_source(sensor, isp, previous); }});
    }
    if (request.recording) {
        venc_config next;
        const int status = append_recording_reconfiguration(graph, mode, *request.recording, plan, next);
        if (status != CONTROL_OK) { return status; }
        selected = next;
    }
    return CONTROL_OK;
}
}
video_reconfiguration_result pipeline::reconfigure_video(const video_reconfiguration_request& request)
{
    // 计划及其持有节点必须在状态锁释放后析构，包括预检失败和异常路径。
    auto state = std::make_unique<reconfiguration_state>();
    video_reconfiguration_result result;
    std::optional<venc_config> selected;
    control_lock lock(*this);
    if (!lock.owns_lock()) { result.status = CONTROL_WOULD_BLOCK; return result; }
    if (!m_initialized || m_reconfiguration || m_running || !m_cleanup_order.empty() ||
        !m_preparing_feature.empty() || m_releasing_resources || m_controlling_features) { return result; }
    {
        external_call unlocked(*this);
        result.status = build_video_reconfiguration(*this, request, state->plan, selected);
    }
    if (result.status != CONTROL_OK) { return result; }
    result.execution_attempted = true;
    result.status = reconfigure_features_inner(state);
    if (result.status == CONTROL_OK) { result.encoder = selected; }
    return result;
}
}

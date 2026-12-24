#include "hal_pipeline.h"
#include "hal_node_factory.h"
#include "hal_bitstream_sink.h"
#include "hal_display.h"
#include "hal_preview_geometry.h"
#include "hal_scl_configuration.h"
#include "hal_video_resources.h"
#include <thread>
#include <utility>
namespace hal {
namespace {
// 通用逻辑角色；具体硬件编号和限制由factory/adaptor负责。
constexpr node_id kSensorId = 0, kIspId = 0, kDisplayId = 0;
constexpr node_id kRecordingSclId = 1, kRecordingEncoderId = 0, kRecordingFileId = 0, kPreviewSclId = 0;
constexpr std::uint32_t kRecordingIspOutputPort = 1, kRecordingSclOutputPort = 0, kPreviewSclOutputPort = 1;
constexpr const char* kRecordingFeature = "recording";
}
struct recording_preparation_state {
    pipeline* owner = nullptr;
    node_factory* factory = nullptr;
    std::thread::id thread;
    recording_pipeline_request request;
    sensor_mode target;
    std::optional<sensor_mode> previous;
    std::weak_ptr<node> observed_source;
    bool had_source = false;
    std::shared_ptr<hal_display> display;
    int geometry_status = CONTROL_UNSUPPORTED;
    scl_output_config preview;
};
recording_preparation::recording_preparation() = default;
recording_preparation::~recording_preparation() = default;
recording_preparation::recording_preparation(recording_preparation&&) noexcept = default;
recording_preparation& recording_preparation::operator=(recording_preparation&&) noexcept = default;
bool recording_preparation::valid() const { return bool(m_state); }
sensor_mode recording_preparation::source() const { return m_state ? m_state->target : sensor_mode{}; }
std::optional<sensor_mode> recording_preparation::previous_source() const
{ return m_state ? m_state->previous : std::nullopt; }
bool recording_preparation::has_display() const { return m_state && bool(m_state->display); }
int recording_preparation::preview_output(scl_output_config& output) const
{
    if (!m_state) { return CONTROL_INVALID_STATE; }
    if (m_state->geometry_status == CONTROL_OK) { output = m_state->preview; }
    return m_state->geometry_status;
}
namespace {
bool same_encoding(const venc_config& a, const venc_config& b)
{
    return a.codec == b.codec && a.width == b.width && a.height == b.height &&
        std::uint64_t(a.fps_num) * b.fps_den == std::uint64_t(b.fps_num) * a.fps_den &&
        a.rate_control == b.rate_control && a.bitrate_bps == b.bitrate_bps && a.gop_frames == b.gop_frames;
}
int resolve_recording_selection(recording_preparation_state& plan)
{
    const auto& request = *plan.request.selection;
    auto& target = plan.target;
    auto sensor = std::dynamic_pointer_cast<hal::hal_sensor>(
        plan.owner->get_node(hal::HW_TYPE_SENSOR, kSensorId));
    const bool source_exists = bool(sensor);
    plan.had_source = source_exists;
    plan.observed_source = sensor;
    if (!sensor) {
        const auto created = plan.factory->create_hal_adaptor(hal::HW_TYPE_SENSOR, kSensorId);
        if (created.status != hal::CONTROL_OK) { return created.status; }
        sensor = std::dynamic_pointer_cast<hal::hal_sensor>(created.value);
        if (!sensor) { return hal::CONTROL_UNSUPPORTED; }
    }
    hal::sensor_mode current = plan.request.initial_source;
    if (source_exists) {
        const int status = sensor->get_mode(current);
        if (status != hal::CONTROL_OK) { return status; }
    }
    if (source_exists) { plan.previous = current; }
    auto display = std::dynamic_pointer_cast<hal::hal_display>(
        plan.owner->get_node(hal::HW_TYPE_LINUX_FB, kDisplayId));
    if (!display) {
        const auto created = plan.factory->create_hal_adaptor(hal::HW_TYPE_LINUX_FB, kDisplayId);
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
    if (request.size_selection == video_size_selection::explicit_size &&
        (landscape ? request.encoder.width <= request.encoder.height : request.encoder.height <= request.encoder.width)) {
        return hal::CONTROL_INVALID_ARGUMENT;
    }
    std::vector<hal::sensor_mode> modes;
    auto status = sensor->get_supported_modes(modes);
    if (status != hal::CONTROL_OK) { return status; }
    status = select_adaptive_sensor_mode(modes, landscape, request.encoder.fps_num, request.encoder.fps_den, target);
    if (status != hal::CONTROL_OK) { return status; }
    // 能力查询不分配编码资源；先排除列表外/格式/帧率请求，再调整预览源。
    const auto created = plan.factory->create_hal_adaptor(hal::HW_TYPE_VENC, kRecordingEncoderId);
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
            (request.bitrate_selection == video_bitrate_selection::recommended && !profile.recommended_bitrate_bps) ||
            (request.size_selection == video_size_selection::explicit_size &&
             (profile.width != config.width || profile.height != config.height))) { continue; }
        candidate_found = true; break;
    }
    if (!candidate_found) { return hal::CONTROL_UNSUPPORTED; }
    plan.display = display;
    if (display && source_exists && plan.owner->get_feature_status("preview").prepared) {
        display_size area;
        plan.geometry_status = display->get_recommended_input_size(area);
        if (plan.geometry_status == CONTROL_OK) {
            const auto scl = std::dynamic_pointer_cast<hal_scl>(plan.owner->get_node(HW_TYPE_SCL, kPreviewSclId));
            if (!scl) { plan.geometry_status = CONTROL_INVALID_STATE; }
            else {
                scl_output_capabilities caps;
                plan.geometry_status = scl->get_output_capabilities(kPreviewSclOutputPort, caps);
                if (plan.geometry_status == CONTROL_OK) {
                    plan.geometry_status = fit_preview_output(area, caps, target, plan.preview);
                }
            }
        }
    }
    return CONTROL_OK;
}
int select_recording_encoding(recording_preparation_state& plan, venc_config& config)
{
    const auto& request = *plan.request.selection;
    const auto sensor = std::dynamic_pointer_cast<hal::hal_sensor>(
        plan.owner->get_node(hal::HW_TYPE_SENSOR, kSensorId));
    const auto scl = std::dynamic_pointer_cast<hal::hal_scl>(
        plan.owner->get_node(hal::HW_TYPE_SCL, kRecordingSclId));
    if (!sensor || !scl) { return hal::CONTROL_INVALID_STATE; }
    video_selection_context context;
    auto status = sensor->get_mode(context.sensor);
    if (status != 0) { return status; }
    status = scl->get_output_capabilities(kRecordingSclOutputPort, context.scl_capabilities);
    if (status != 0) { return status; }
    context.direction = context.sensor.width > context.sensor.height
        ? video_direction::landscape : video_direction::portrait;
    auto display = std::dynamic_pointer_cast<hal::hal_display>(
        plan.owner->get_node(hal::HW_TYPE_LINUX_FB, kDisplayId));
    if (!display) {
        const auto created = plan.factory->create_hal_adaptor(hal::HW_TYPE_LINUX_FB, kDisplayId);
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
                ? video_direction::landscape : video_direction::portrait;
        } else if (status != hal::CONTROL_UNSUPPORTED) { return status; }
    }
    const auto created = plan.factory->create_hal_adaptor(hal::HW_TYPE_VENC, kRecordingEncoderId);
    if (created.status != 0) { return created.status; }
    const auto encoder = std::dynamic_pointer_cast<hal::hal_venc>(created.value);
    if (!encoder) { return hal::CONTROL_UNSUPPORTED; }
    std::vector<hal::venc_profile> profiles;
    status = encoder->get_supported_profiles(profiles);
    if (status != 0) { return status; }
    resolved_video_encoding selected;
    status = select_video_encoding(request, context, profiles, selected);
    if (status != 0) { return status; }
    config = selected.encoder;
    return hal::CONTROL_OK;
}

node_creation_result create_recording_encoder(node_factory& factory, const venc_config& config)
{
    auto created = factory.create_hal_adaptor(HW_TYPE_VENC, kRecordingEncoderId);
    if (created.status != CONTROL_OK) { return created; }
    const auto encoder = std::dynamic_pointer_cast<hal_venc>(created.value);
    if (!encoder) { return {CONTROL_UNSUPPORTED, nullptr}; }
    venc_config defaults;
    auto status = encoder->get_config(defaults);
    if (status == CONTROL_OK) { status = encoder->set_config(config); }
    if (status != CONTROL_OK) { return {status, nullptr}; }
    return {CONTROL_OK, encoder};
}
int validate_recording_source(const recording_preparation_state& plan)
{
    const auto existing = plan.owner->get_node(HW_TYPE_SENSOR, kSensorId);
    if (plan.had_source) {
        const auto observed = plan.observed_source.lock();
        if (!observed || observed != existing) { return CONTROL_WOULD_BLOCK; }
    } else if (existing) { return CONTROL_WOULD_BLOCK; }
    return CONTROL_OK;
}
std::int8_t prepare_recording_resources(pipeline::resource_request& resources,
    recording_preparation_state& plan, recording_pipeline_result& result)
{
    auto& graph = *plan.owner;
    auto& factory = *plan.factory;
    const auto checked = validate_recording_source(plan);
    if (checked != CONTROL_OK) { return static_cast<std::int8_t>(checked); }
    sensor_mode source;
    auto status = acquire_video_source(resources, graph, factory, kSensorId, plan.target, source);
    if (status != CONTROL_OK) { return status; }
    status = acquire_video_node(resources, factory, HW_TYPE_ISP, kIspId);
    if (status != CONTROL_OK) { return status; }
    status = resources.connect(HW_TYPE_SENSOR, kSensorId, 0, HW_TYPE_ISP, kIspId, 0);
    if (status != CONTROL_OK) { return status; }
    status = acquire_video_node(resources, factory, HW_TYPE_SCL, kRecordingSclId);
    if (status != CONTROL_OK) { return status; }
    status = resources.connect(HW_TYPE_ISP, kIspId, kRecordingIspOutputPort, HW_TYPE_SCL, kRecordingSclId, 0);
    if (status != CONTROL_OK) { return status; }
    auto config = plan.request.encoder;
    if (plan.request.selection) {
        const int selected = select_recording_encoding(plan, config);
        if (selected != CONTROL_OK) { return static_cast<std::int8_t>(selected); }
    }
    const auto scl = std::dynamic_pointer_cast<hal_scl>(graph.get_node(HW_TYPE_SCL, kRecordingSclId));
    scl_output_config baseline;
    status = configure_video_scl_output(resources, graph, scl, kRecordingSclId, kRecordingSclOutputPort,
        {true, {}, config.width, config.height}, baseline);
    if (status != CONTROL_OK) { return status; }
    media_info info;
    const auto queried = scl->get_outport(kRecordingSclOutputPort)->get_media_info(info);
    if (queried != CONTROL_OK) { return static_cast<std::int8_t>(queried); }
    if (info.width != config.width || info.height != config.height || !info.fps_num || !info.fps_den ||
        std::uint64_t(info.fps_num) * config.fps_den < std::uint64_t(config.fps_num) * info.fps_den) {
        return CONTROL_UNSUPPORTED;
    }
    status = resources.acquire_node(HW_TYPE_VENC, kRecordingEncoderId,
        [&factory, config] { return create_recording_encoder(factory, config); });
    if (status != CONTROL_OK) { return status; }
    const auto encoder = std::dynamic_pointer_cast<hal_venc>(graph.get_node(HW_TYPE_VENC, kRecordingEncoderId));
    if (!encoder) { return CONTROL_UNSUPPORTED; }
    venc_config accepted;
    const auto accepted_status = encoder->get_config(accepted);
    if (accepted_status != CONTROL_OK) { return static_cast<std::int8_t>(accepted_status); }
    if (!same_encoding(accepted, config)) { return CONTROL_INVALID_STATE; }
    status = resources.connect(HW_TYPE_SCL, kRecordingSclId, kRecordingSclOutputPort, HW_TYPE_VENC, kRecordingEncoderId, 0);
    if (status != CONTROL_OK) { return status; }
    status = acquire_video_node(resources, factory, HW_TYPE_BITSTREAM_SINK, kRecordingFileId);
    if (status != CONTROL_OK) { return status; }
    if (!std::dynamic_pointer_cast<hal_bitstream_sink>(graph.get_node(HW_TYPE_BITSTREAM_SINK, kRecordingFileId))) {
        return CONTROL_UNSUPPORTED;
    }
    status = resources.connect(HW_TYPE_VENC, kRecordingEncoderId, 0, HW_TYPE_BITSTREAM_SINK, kRecordingFileId, 0);
    if (status == CONTROL_OK) { result = {source, config, baseline}; }
    return status;
}
}
int pipeline::resolve_recording(node_factory& factory, const recording_pipeline_request& request,
    recording_preparation& output)
{
    // 查询对象须在状态锁释放后销毁；factory及pipeline须覆盖上下文寿命。
    std::unique_ptr<recording_preparation_state> state;
    control_lock lock(*this);
    if (!lock.owns_lock()) { return CONTROL_WOULD_BLOCK; }
    if (!m_initialized || m_reconfiguration || m_running || !m_cleanup_order.empty() ||
        !m_preparing_feature.empty() || m_releasing_resources || m_controlling_features || output.valid() ||
        m_features.count(kRecordingFeature)) { return CONTROL_INVALID_STATE; }
    if (request.selection) {
        const auto valid = validate_video_request(*request.selection);
        if (valid != CONTROL_OK) { return valid; }
    } else {
        const auto& config = request.encoder;
        const bool codec = config.codec == video_codec::H264 || config.codec == video_codec::H265 || config.codec == video_codec::MJPEG;
        if (!codec || !config.width || !config.height || !config.fps_num || !config.fps_den ||
            config.rate_control != rate_control_mode::CBR || !config.bitrate_bps ||
            (config.codec != video_codec::MJPEG && !config.gop_frames)) { return CONTROL_INVALID_ARGUMENT; }
    }
    if (request.selection && (!request.initial_source.width || !request.initial_source.height ||
        !request.initial_source.fps_num || !request.initial_source.fps_den || request.source_override)) {
        return CONTROL_INVALID_ARGUMENT;
    }
    if (request.source_override && (!request.source_override->width || !request.source_override->height ||
        !request.source_override->fps_num || !request.source_override->fps_den)) { return CONTROL_INVALID_ARGUMENT; }
    state = std::make_unique<recording_preparation_state>();
    state->owner = this; state->factory = &factory; state->thread = std::this_thread::get_id(); state->request = request;
    int status = CONTROL_OK;
    {
        external_call unlocked(*this);
        if (request.selection) { status = resolve_recording_selection(*state); }
        else {
            state->target = request.source_override.value_or(sensor_mode{
                request.encoder.width, request.encoder.height, request.encoder.fps_num, request.encoder.fps_den});
            const auto source = get_node(HW_TYPE_SENSOR, kSensorId);
            state->had_source = bool(source); state->observed_source = source;
        }
    }
    if (status == CONTROL_OK) { output.m_state = std::move(state); }
    return status;
}
int pipeline::prepare_recording(recording_preparation&& preparation, recording_pipeline_result& result)
{
    auto state = std::move(preparation.m_state);
    if (!state || state->owner != this || state->thread != std::this_thread::get_id()) { return CONTROL_INVALID_STATE; }
    recording_pipeline_result prepared;
    bool executed = false;
    const int status = prepare_feature(kRecordingFeature, [&state, &prepared, &executed](resource_request& resources) {
        executed = true;
        return prepare_recording_resources(resources, *state, prepared);
    });
    if (status != CONTROL_OK) { return status; }
    if (!executed) { return CONTROL_INVALID_STATE; }
    result = prepared;
    return CONTROL_OK;
}
}

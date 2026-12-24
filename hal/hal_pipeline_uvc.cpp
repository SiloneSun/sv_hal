#include "hal_pipeline.h"
#include "hal_node_factory.h"
#include "hal_scl_configuration.h"
#include "hal_video_resources.h"
#include <thread>
#include <utility>
namespace hal {
namespace {
// 沿用现有逻辑角色，平台物理映射仍由factory/adaptor实现。
constexpr node_id kSourceId = 0, kUvcSclId = 1, kUvcEncoderId = 0, kUvcSinkId = 0;
constexpr std::uint32_t kSourceOutput = 0, kNodeInput = 0, kEncoderOutput = 0;
constexpr std::uint32_t kUvcIspPort = 1, kUvcSclPort = 0;
constexpr const char* kUvcFeature = "uvc";
bool valid_uvc_stream_config(const uvc_stream_config& config)
{
    return (config.codec == video_codec::H264 || config.codec == video_codec::MJPEG) &&
        config.width && config.height && config.fps_num && config.fps_den;
}
}
struct uvc_stream_preparation_state {
    pipeline* owner = nullptr;
    node_factory* factory = nullptr;
    std::thread::id thread;
    uvc_stream_config config;
    sensor_mode target;
    venc_config encoder;
    std::weak_ptr<node> observed_source;
    bool had_source = false;
};
uvc_stream_preparation::uvc_stream_preparation() = default;
uvc_stream_preparation::~uvc_stream_preparation() = default;
uvc_stream_preparation::uvc_stream_preparation(uvc_stream_preparation&&) noexcept = default;
uvc_stream_preparation& uvc_stream_preparation::operator=(uvc_stream_preparation&&) noexcept = default;
bool uvc_stream_preparation::valid() const { return bool(m_state); }
sensor_mode uvc_stream_preparation::source() const { return m_state ? m_state->target : sensor_mode{}; }
namespace {
int resolve_uvc_stream_configuration(uvc_stream_preparation_state& plan)
{
    const auto& config = plan.config;
    auto& selected = plan.target;
    auto& encoder = plan.encoder;
    // 创建/校验输出端在释放录像之前完成；不支持的平台无副作用拒绝。
    const auto sink = plan.factory->create_hal_adaptor(hal::HW_TYPE_UVC_SINK, kUvcSinkId);
    if (sink.status != hal::CONTROL_OK) { return sink.status; }
    const auto output = std::dynamic_pointer_cast<hal::hal_uvc_sink>(sink.value);
    if (!output) { return hal::CONTROL_UNSUPPORTED; }
    int status = output->set_config(config);
    if (status != hal::CONTROL_OK) { return status; }
    const auto created = plan.factory->create_hal_adaptor(hal::HW_TYPE_VENC, kUvcEncoderId);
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
    const auto existing = plan.owner->get_node(hal::HW_TYPE_SENSOR, kSourceId);
    plan.observed_source = existing;
    plan.had_source = bool(existing);
    auto sensor = std::dynamic_pointer_cast<hal::hal_sensor>(existing);
    if (!sensor) {
        const auto source = plan.factory->create_hal_adaptor(hal::HW_TYPE_SENSOR, kSourceId);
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
node_creation_result create_uvc_stream_encoder(node_factory& factory, const venc_config& config)
{
    const auto created = factory.create_hal_adaptor(HW_TYPE_VENC, kUvcEncoderId);
    if (created.status != CONTROL_OK) { return created; }
    const auto encoder = std::dynamic_pointer_cast<hal_venc>(created.value);
    if (!encoder) { return {CONTROL_UNSUPPORTED, nullptr}; }
    const int status = encoder->set_config(config);
    return status == CONTROL_OK ? created : node_creation_result{status, nullptr};
}
node_creation_result create_uvc_stream_sink(node_factory& factory, const uvc_stream_config& config)
{
    const auto created = factory.create_hal_adaptor(HW_TYPE_UVC_SINK, kUvcSinkId);
    if (created.status != CONTROL_OK) { return created; }
    const auto sink = std::dynamic_pointer_cast<hal_uvc_sink>(created.value);
    if (!sink) { return {CONTROL_UNSUPPORTED, nullptr}; }
    const int status = sink->set_config(config);
    return status == CONTROL_OK ? created : node_creation_result{status, nullptr};
}
int validate_uvc_stream_source(const uvc_stream_preparation_state& plan)
{
    // resolve可在录像预热时查询，实际申请前必须由App撤回录像，不能悄悄复用其编码分支。
    if (plan.owner->get_feature_status("recording").exists) { return CONTROL_RESOURCE_BUSY; }
    const auto existing = plan.owner->get_node(HW_TYPE_SENSOR, kSourceId);
    if (!existing) {
        // 无预览时，正常释放录像预热会一并撤回原Sensor；允许按已解析目标新建。
        return CONTROL_OK;
    }
    if (!plan.had_source || existing != plan.observed_source.lock()) { return CONTROL_WOULD_BLOCK; }
    return CONTROL_OK;
}
std::int8_t prepare_uvc_stream_resources(pipeline::resource_request& resources,
    uvc_stream_preparation_state& plan, uvc_stream_pipeline_result& result)
{
    auto& graph = *plan.owner;
    auto& factory = *plan.factory;
    const int valid = validate_uvc_stream_source(plan);
    if (valid != CONTROL_OK) { return static_cast<std::int8_t>(valid); }
    sensor_mode actual;
    auto status = acquire_video_source(resources, graph, factory, kSourceId, plan.target, actual);
    if (status != CONTROL_OK) { return status; }
    status = acquire_video_node(resources, factory, HW_TYPE_ISP, kSourceId);
    if (status != CONTROL_OK) { return status; }
    status = resources.connect(HW_TYPE_SENSOR, kSourceId, kSourceOutput, HW_TYPE_ISP, kSourceId, kNodeInput);
    if (status != CONTROL_OK) { return status; }
    status = acquire_video_node(resources, factory, HW_TYPE_SCL, kUvcSclId);
    if (status != CONTROL_OK) { return status; }
    status = resources.connect(HW_TYPE_ISP, kSourceId, kUvcIspPort, HW_TYPE_SCL, kUvcSclId, kNodeInput);
    if (status != CONTROL_OK) { return status; }
    const auto scl = std::dynamic_pointer_cast<hal_scl>(graph.get_node(HW_TYPE_SCL, kUvcSclId));
    if (!scl) { return CONTROL_UNSUPPORTED; }
    scl_output_config previous;
    status = static_cast<std::int8_t>(scl->get_output_config(kUvcSclPort, previous));
    if (status != CONTROL_OK) { return status; }
    const auto target = plan.target;
    const auto config = plan.encoder;
    status = resources.configure(scl_output_config_key(kUvcSclId, kUvcSclPort),
        [scl, target, config] { return apply_video_encoding_output(scl, kNodeInput, kUvcSclPort, target, config); },
        [owner = &graph, scl, previous] { return restore_scl_output(*owner, scl, kUvcSclId, kUvcSclPort, previous); });
    if (status != CONTROL_OK) { return status; }
    status = resources.acquire_node(HW_TYPE_VENC, kUvcEncoderId,
        [&factory, config] { return create_uvc_stream_encoder(factory, config); });
    if (status != CONTROL_OK) { return status; }
    status = resources.connect(HW_TYPE_SCL, kUvcSclId, kUvcSclPort, HW_TYPE_VENC, kUvcEncoderId, kNodeInput);
    if (status != CONTROL_OK) { return status; }
    status = resources.acquire_node(HW_TYPE_UVC_SINK, kUvcSinkId,
        [&factory, stream = plan.config] { return create_uvc_stream_sink(factory, stream); });
    if (status != CONTROL_OK) { return status; }
    status = resources.connect(HW_TYPE_VENC, kUvcEncoderId, kEncoderOutput, HW_TYPE_UVC_SINK, kUvcSinkId, kNodeInput);
    if (status == CONTROL_OK) { result = {actual, config}; }
    return status;
}
}
int pipeline::resolve_uvc_stream(node_factory& factory, const uvc_stream_config& config,
    uvc_stream_preparation& output)
{
    // 临时查询对象必须在释放状态锁后析构；控制权仍覆盖factory和能力查询。
    std::unique_ptr<uvc_stream_preparation_state> state;
    control_lock lock(*this);
    if (!lock.owns_lock()) { return CONTROL_WOULD_BLOCK; }
    if (!m_initialized || m_reconfiguration || m_running || !m_cleanup_order.empty() ||
        !m_preparing_feature.empty() || m_releasing_resources || m_controlling_features || output.valid() ||
        m_features.count(kUvcFeature)) { return CONTROL_INVALID_STATE; }
    if (!valid_uvc_stream_config(config)) { return CONTROL_INVALID_ARGUMENT; }
    state = std::make_unique<uvc_stream_preparation_state>();
    state->owner = this; state->factory = &factory; state->thread = std::this_thread::get_id(); state->config = config;
    int status;
    { external_call unlocked(*this); status = resolve_uvc_stream_configuration(*state); }
    if (status == CONTROL_OK) { output.m_state = std::move(state); }
    return status;
}
int pipeline::prepare_uvc_stream(uvc_stream_preparation&& preparation, uvc_stream_pipeline_result& result)
{
    auto state = std::move(preparation.m_state);
    if (!state || state->owner != this || state->thread != std::this_thread::get_id()) { return CONTROL_INVALID_STATE; }
    uvc_stream_pipeline_result prepared;
    bool executed = false;
    const int status = prepare_feature(kUvcFeature, [&state, &prepared, &executed](resource_request& resources) {
        executed = true;
        return prepare_uvc_stream_resources(resources, *state, prepared);
    });
    if (status != CONTROL_OK) { return status; }
    if (!executed) { return CONTROL_INVALID_STATE; }
    result = prepared;
    return CONTROL_OK;
}
}

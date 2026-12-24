#include "hal_pipeline.h"
#include "hal_node_factory.h"
#include "hal_linux_fb.h"
#include "hal_sensor_mode_selection.h"
#include "hal_preview_geometry.h"
#include "hal_scl_configuration.h"
#include "hal_video_resources.h"
#include <optional>
#include <thread>
#include <utility>
namespace hal {
namespace {
// 现有逻辑角色布局；它们不是SigmaStar硬件Dev/Chn编号，平台支持由factory校验。
constexpr node_id kSourceId = 0, kPreviewSclId = 0, kDisplayId = 0;
constexpr std::uint32_t kSourceOutput = 0, kPreviewIspOutput = 0, kPreviewSclOutput = 1;
constexpr const char* kPreviewFeature = "preview";
}
struct preview_preparation_state {
    pipeline* owner = nullptr;
    node_factory* factory = nullptr;
    std::thread::id thread;
    preview_request request;
    sensor_mode target;
    std::shared_ptr<hal_display> display;
    std::weak_ptr<node> observed_source;
    bool had_source = false;
    std::optional<display_rotation> rotation;
};
preview_preparation::preview_preparation() = default;
preview_preparation::~preview_preparation() = default;
preview_preparation::preview_preparation(preview_preparation&&) noexcept = default;
preview_preparation& preview_preparation::operator=(preview_preparation&&) noexcept = default;
bool preview_preparation::valid() const { return bool(m_state); }
sensor_mode preview_preparation::source() const { return m_state ? m_state->target : sensor_mode{}; }
namespace {
int resolve_source_and_display(preview_preparation_state& plan)
{
    auto& graph = *plan.owner;
    auto& factory = *plan.factory;
    const auto existing = graph.get_node(HW_TYPE_SENSOR, kSourceId);
    plan.observed_source = existing;
    plan.had_source = bool(existing);
    auto sensor = std::dynamic_pointer_cast<hal_sensor>(existing);
    plan.target = plan.request.initial_source;
    if (plan.request.preserve_source) {
        if (!sensor) { return CONTROL_INVALID_STATE; }
        const int status = sensor->get_mode(plan.target);
        if (status != CONTROL_OK) { return status; }
        const auto created = factory.create_hal_adaptor(HW_TYPE_LINUX_FB, kDisplayId);
        if (created.status != CONTROL_OK) { return created.status; }
        plan.display = std::dynamic_pointer_cast<hal_display>(created.value);
        return plan.display ? CONTROL_OK : CONTROL_UNSUPPORTED;
    }
    if (!sensor) {
        const auto created = factory.create_hal_adaptor(HW_TYPE_SENSOR, kSourceId);
        if (created.status != CONTROL_OK) { return created.status; }
        sensor = std::dynamic_pointer_cast<hal_sensor>(created.value);
        if (!sensor) { return CONTROL_UNSUPPORTED; }
    }
    const auto created = factory.create_hal_adaptor(HW_TYPE_LINUX_FB, kDisplayId);
    if (created.status != CONTROL_OK) { return created.status; }
    plan.display = std::dynamic_pointer_cast<hal_display>(created.value);
    if (!plan.display) { return CONTROL_UNSUPPORTED; }
    display_rotation rotation;
    int status = plan.display->get_rotation(rotation);
    if (status == CONTROL_UNSUPPORTED) {
        // 保持旧调用语义：无方向能力，有源时保持源，无源时用业务给出的初始规格。
        return existing ? sensor->get_mode(plan.target) : CONTROL_OK;
    }
    if (status != CONTROL_OK) { return status; }
    plan.rotation = rotation;
    std::vector<sensor_mode> modes;
    status = sensor->get_supported_modes(modes);
    if (status != CONTROL_OK) { return status; }
    const bool landscape = rotation == display_rotation::ROTATION_90 || rotation == display_rotation::ROTATION_270;
    return select_adaptive_sensor_mode(modes, landscape, plan.request.initial_source.fps_num,
        plan.request.initial_source.fps_den, plan.target);
}
int validate_preview_source(const preview_preparation_state& plan)
{
    const auto existing = plan.owner->get_node(HW_TYPE_SENSOR, kSourceId);
    // 业务协调可重配同一个源，但不能拿旧上下文接到另一组新源上。
    if (plan.had_source) {
        const auto observed = plan.observed_source.lock();
        if (!observed || existing != observed) { return CONTROL_WOULD_BLOCK; }
    } else if (existing) { return CONTROL_WOULD_BLOCK; }
    if (!existing) { return CONTROL_OK; }
    const auto sensor = std::dynamic_pointer_cast<hal_sensor>(existing);
    if (!sensor) { return CONTROL_UNSUPPORTED; }
    sensor_mode current;
    const int status = sensor->get_mode(current);
    if (status != CONTROL_OK) { return status; }
    if (plan.request.preserve_source &&
        (current.width != plan.target.width || current.height != plan.target.height ||
         std::uint64_t(current.fps_num) * plan.target.fps_den != std::uint64_t(plan.target.fps_num) * current.fps_den)) {
        return CONTROL_WOULD_BLOCK;
    }
    return sensor_mode_covers(current, plan.target) ? CONTROL_OK : CONTROL_UNSUPPORTED;
}
std::int8_t prepare_preview_resources(pipeline::resource_request& resources,
    preview_preparation_state& plan, preview_result& result)
{
    auto& graph = *plan.owner;
    auto& factory = *plan.factory;
    int checked = validate_preview_source(plan);
    if (checked != CONTROL_OK) { return static_cast<std::int8_t>(checked); }
    sensor_mode current;
    auto status = acquire_video_source(resources, graph, factory, kSourceId, plan.target, current);
    if (status != CONTROL_OK) { return status; }
    status = acquire_video_node(resources, factory, HW_TYPE_ISP, kSourceId);
    if (status != CONTROL_OK) { return status; }
    status = resources.connect(HW_TYPE_SENSOR, kSourceId, kSourceOutput, HW_TYPE_ISP, kSourceId, 0);
    if (status != CONTROL_OK) { return status; }
    status = acquire_video_node(resources, factory, HW_TYPE_SCL, kPreviewSclId);
    if (status != CONTROL_OK) { return status; }
    status = resources.connect(HW_TYPE_ISP, kSourceId, kPreviewIspOutput, HW_TYPE_SCL, kPreviewSclId, 0);
    if (status != CONTROL_OK) { return status; }
    const auto scl = std::dynamic_pointer_cast<hal_scl>(graph.get_node(HW_TYPE_SCL, kPreviewSclId));
    if (!scl) { return CONTROL_UNSUPPORTED; }
    auto output = plan.request.fallback_output;
    display_size area;
    checked = plan.display->get_recommended_input_size(area);
    if (checked == CONTROL_OK) {
        scl_output_capabilities caps;
        checked = scl->get_output_capabilities(kPreviewSclOutput, caps);
        if (checked == CONTROL_OK) { checked = fit_preview_output(area, caps, plan.target, output); }
    }
    if (checked != CONTROL_OK && checked != CONTROL_UNSUPPORTED) { return static_cast<std::int8_t>(checked); }
    // 方向检查保留在尺寸建议之后、输出配置之前，沿用旧失败回退时序。
    if (plan.rotation) {
        display_rotation confirmed;
        checked = plan.display->get_rotation(confirmed);
        if (checked != CONTROL_OK) { return static_cast<std::int8_t>(checked); }
        if (confirmed != *plan.rotation) { return CONTROL_WOULD_BLOCK; }
    }
    scl_output_config baseline;
    status = configure_video_scl_output(resources, graph, scl, kPreviewSclId, kPreviewSclOutput, output, baseline);
    if (status != CONTROL_OK) { return status; }
    status = resources.acquire_node(HW_TYPE_LINUX_FB, kDisplayId,
        [&plan] { return node_creation_result{CONTROL_OK, plan.display}; });
    if (status != CONTROL_OK) { return status; }
    if (!std::dynamic_pointer_cast<hal_linux_fb>(graph.get_node(HW_TYPE_LINUX_FB, kDisplayId))) { return CONTROL_UNSUPPORTED; }
    if (plan.rotation) {
        checked = plan.display->set_presentation_rotation(*plan.rotation);
        if (checked != CONTROL_OK && checked != CONTROL_UNSUPPORTED) { return static_cast<std::int8_t>(checked); }
    }
    status = resources.connect(HW_TYPE_SCL, kPreviewSclId, kPreviewSclOutput, HW_TYPE_LINUX_FB, kDisplayId, 0);
    if (status == CONTROL_OK) { result = {current, output, baseline}; }
    return status;
}
}
int pipeline::resolve_preview(node_factory& factory, const preview_request& request, preview_preparation& output)
{
    // 声明早于锁：异常/失败销毁暂存的查询对象时，pipeline状态锁已经释放。
    std::unique_ptr<preview_preparation_state> state;
    control_lock lock(*this);
    if (!lock.owns_lock()) { return CONTROL_WOULD_BLOCK; }
    if (!m_initialized || m_reconfiguration || m_running || !m_cleanup_order.empty() ||
        !m_preparing_feature.empty() || m_releasing_resources || m_controlling_features || output.valid() ||
        m_features.count(kPreviewFeature)) { return CONTROL_INVALID_STATE; }
    if (!request.initial_source.width || !request.initial_source.height ||
        !request.initial_source.fps_num || !request.initial_source.fps_den) { return CONTROL_INVALID_ARGUMENT; }
    state = std::make_unique<preview_preparation_state>();
    state->owner = this; state->factory = &factory; state->thread = std::this_thread::get_id(); state->request = request;
    int status;
    { external_call unlocked(*this); status = resolve_source_and_display(*state); }
    if (status == CONTROL_OK) { output.m_state = std::move(state); }
    return status;
}
int pipeline::prepare_preview(preview_preparation&& preparation, preview_result& result)
{
    // 即使参数非法也消费上下文，不允许失败后重放已可能部分执行的准备。
    auto state = std::move(preparation.m_state);
    if (!state || state->owner != this || state->thread != std::this_thread::get_id()) { return CONTROL_INVALID_STATE; }
    preview_result prepared;
    bool executed = false;
    const int status = prepare_feature(kPreviewFeature, [&state, &prepared, &executed](resource_request& resources) {
        executed = true;
        return prepare_preview_resources(resources, *state, prepared);
    });
    if (status != CONTROL_OK) { return status; }
    // 其他调用已准备preview时，不能用默认输出假报本次上下文执行成功。
    if (!executed) { return CONTROL_INVALID_STATE; }
    result = prepared;
    return CONTROL_OK;
}
}

#include "hal_pipeline.h"
#include "hal_node_factory.h"
namespace hal {
namespace {
std::int8_t acquire_audio(pipeline::resource_request& resources, pipeline& graph,
    node_factory& factory, const audio_config& config)
{
    auto status = resources.acquire_node(HW_TYPE_AUDIO_CAPTURE, kDefaultNodeId, [&] {
        auto created = factory.create_hal_adaptor(HW_TYPE_AUDIO_CAPTURE, kDefaultNodeId);
        if (created.status != CONTROL_OK) { return created; }
        auto source = std::dynamic_pointer_cast<hal_audio_capture>(created.value);
        const int configured = source ? source->set_config(config) : CONTROL_UNSUPPORTED;
        return node_creation_result{configured, configured == CONTROL_OK ? created.value : nullptr};
    });
    if (status != CONTROL_OK) { return status; }
    auto source = std::dynamic_pointer_cast<hal_audio_capture>(graph.get_node(HW_TYPE_AUDIO_CAPTURE, kDefaultNodeId));
    audio_config existing;
    if (!source) { return CONTROL_UNSUPPORTED; }
    const int queried = source->get_config(existing);
    if (queried != CONTROL_OK) { return static_cast<std::int8_t>(queried); }
    if (!same_audio_config(existing, config)) { return CONTROL_RESOURCE_BUSY; }
    status = resources.acquire_node(HW_TYPE_UAC_SINK, kDefaultNodeId, [&] {
        auto created = factory.create_hal_adaptor(HW_TYPE_UAC_SINK, kDefaultNodeId);
        if (created.status != CONTROL_OK) { return created; }
        auto sink = std::dynamic_pointer_cast<hal_uac_sink>(created.value);
        const int configured = sink ? sink->set_config(config) : CONTROL_UNSUPPORTED;
        return node_creation_result{configured, configured == CONTROL_OK ? created.value : nullptr};
    });
    if (status != CONTROL_OK) { return status; }
    return resources.connect(HW_TYPE_AUDIO_CAPTURE, kDefaultNodeId, 0, HW_TYPE_UAC_SINK, kDefaultNodeId, 0);
}
}
int pipeline::prepare_uac(node_factory& factory, const audio_config& config)
{
    // 持有一次控制权直到事务结束；设备查询在状态锁外，兼容性检查不能与竞争操作交错。
    std::shared_ptr<hal_audio_capture> source;
    control_lock lock(*this);
    if (!lock.owns_lock()) { return CONTROL_WOULD_BLOCK; }
    if (!valid_audio_config(config)) { return CONTROL_UNSUPPORTED; }
    if (!m_initialized || m_reconfiguration) { return CONTROL_INVALID_STATE; }
    const auto feature = m_features.find("uac");
    if (feature != m_features.end()) {
        if (!feature->second.prepared || feature->second.runtime_failed || feature->second.cleanup_status != CONTROL_OK) { return CONTROL_INVALID_STATE; }
        auto found = m_nodes.find(make_node_name(HW_TYPE_AUDIO_CAPTURE, kDefaultNodeId));
        if (found != m_nodes.end()) { source = std::dynamic_pointer_cast<hal_audio_capture>(found->second); }
        audio_config previous;
        int status = CONTROL_UNSUPPORTED;
        { external_call unlocked(*this); if (source) { status = source->get_config(previous); } }
        if (status != CONTROL_OK) { return status; }
        return same_audio_config(previous, config) ? CONTROL_OK : CONTROL_RESOURCE_BUSY;
    }
    return prepare_feature_inner("uac", [&](resource_request& resources) { return acquire_audio(resources, *this, factory, config); });
}
}

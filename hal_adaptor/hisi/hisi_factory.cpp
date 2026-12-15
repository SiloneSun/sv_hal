#include "hisi_factory.h"

namespace hal_adaptor {

hisi_factory::hisi_factory() = default;
hisi_factory::~hisi_factory() = default;

std::int32_t hisi_factory::query_node_support(hal::HW_TYPE type, hal::node_id id) const
{
    if (type <= hal::HW_TYPE_UNKNOWN || type > hal::HW_TYPE_BITSTREAM_SINK) {
        return hal::CONTROL_INVALID_ARGUMENT;
    }
    if (id != hal::kDefaultNodeId) { return hal::CONTROL_UNSUPPORTED; }
    return hal::CONTROL_UNSUPPORTED;
}

hal::node_creation_result
hisi_factory::create_node(hal::HW_TYPE hw_type, hal::node_id id)
{
    if (id != hal::kDefaultNodeId) { return {hal::CONTROL_UNSUPPORTED, nullptr}; }
    switch (hw_type) {
    case hal::HW_TYPE_SENSOR:
        // 后续在这里创建具体 Sensor 适配节点。
        return {hal::CONTROL_UNSUPPORTED, nullptr};
    default:
        return {hal::CONTROL_UNSUPPORTED, nullptr};
    }
}

}

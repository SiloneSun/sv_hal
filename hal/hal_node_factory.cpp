#include "hal_node_factory.h"
#include <new>

namespace hal {

node_factory::node_factory() = default;
node_factory::~node_factory() = default;

node_creation_result node_factory::create_hal_adaptor(HW_TYPE type, node_id id)
{
    if (type <= HW_TYPE_UNKNOWN || type > HW_TYPE_BITSTREAM_SINK) {
        return {CONTROL_INVALID_ARGUMENT, nullptr};
    }
    const auto supported = query_node_support(type, id);
    if (supported != CONTROL_OK) { return {supported, nullptr}; }
    try {
        auto result = create_node(type, id);
        // 不允许错误结果携带可用节点，或成功结果没有节点。
        if (result.status != CONTROL_OK) { result.value.reset(); }
        else if (!result.value) { result.status = CONTROL_CREATION_FAILED; }
        return result;
    } catch (const std::bad_alloc&) {
        return {CONTROL_NO_MEMORY, nullptr};
    }
}

}

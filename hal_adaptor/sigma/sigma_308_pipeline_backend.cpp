#include "sigma_308_pipeline_backend.h"
#include "sigma_308_endpoint.h"
#include "hal/hal_base_node.h"

namespace hal_adaptor {
std::int8_t sigma_308_pipeline_backend::start_node(hal::node& value)
{
    auto* endpoint = dynamic_cast<sigma_308_endpoint*>(&value);
    // 不兼容的节点直接报错，不在失败后切换为另一种执行路径。
    return endpoint ? endpoint->start_with(m_control) : hal::CONTROL_UNSUPPORTED;
}

std::int8_t sigma_308_pipeline_backend::stop_node(hal::node& value)
{
    auto* endpoint = dynamic_cast<sigma_308_endpoint*>(&value);
    return endpoint ? endpoint->stop_with(m_control) : hal::CONTROL_UNSUPPORTED;
}
}

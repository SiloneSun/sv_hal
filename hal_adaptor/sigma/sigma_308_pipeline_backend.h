#ifndef SIGMA_308_PIPELINE_BACKEND_H
#define SIGMA_308_PIPELINE_BACKEND_H

#include "hal/hal_pipeline_backend.h"
#include "sigma_308_element_control.h"

namespace hal_adaptor {
// 每个 pipeline 有自己的执行工具（内部持有 sv_graph 派生对象）。
// 不登记 BSP 节点，不建立第二套图，不接管 HAL 的排序和资源释放。
class sigma_308_pipeline_backend final : public hal::pipeline_backend {
public:
    std::int8_t start_node(hal::node& value) override;
    std::int8_t stop_node(hal::node& value) override;
private:
    sigma_308_element_control m_control;
};
}
#endif

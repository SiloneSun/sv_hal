#ifndef HAL_ISP_H
#define HAL_ISP_H

#include "hal_base_node.h"

namespace hal {

// ISP 能力抽象。端口数量由具体 adaptor 根据底层能力确定。
class hal_isp : public node {
public:
    ~hal_isp() override = default;

protected:
    hal_isp(std::uint32_t inputs, std::uint32_t outputs) : node(inputs, outputs) {}
};

}
#endif

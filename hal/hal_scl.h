#ifndef HAL_SCL_H
#define HAL_SCL_H

#include "hal_base_node.h"

namespace hal {

// 缩放能力抽象。端口数量由具体 adaptor 根据底层能力确定。
class hal_scl : public node {
public:
    ~hal_scl() override = default;

protected:
    hal_scl(std::uint32_t inputs, std::uint32_t outputs) : node(inputs, outputs) {}
};

}
#endif

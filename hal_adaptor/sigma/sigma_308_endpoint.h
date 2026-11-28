#ifndef SIGMA_308_ENDPOINT_H
#define SIGMA_308_ENDPOINT_H

#include "bsp/308g/endpoint.h"
#include "hal/hal_status.h"

namespace hal_adaptor {
class sigma_308_element_control;

// 仅用于同平台 adaptor 之间取得底层输入口，HAL 和 App 不依赖此接口。
// ISP/SCL/file 根据具体输入口填充能力；源节点默认没有输入口。
class sigma_308_endpoint {
public:
    virtual ~sigma_308_endpoint() = default;
    // 节点维护自身状态，backend 提供其持有的单节点执行工具。
    // 复合节点可在这里组织内部模块；失败时自行回滚内部已启动模块。
    virtual std::int8_t start_with(sigma_308_element_control&)
    { return hal::CONTROL_UNSUPPORTED; }
    virtual std::int8_t stop_with(sigma_308_element_control&)
    { return hal::CONTROL_UNSUPPORTED; }
    // 失败时不修改 endpoint。
    virtual bool get_input_endpoint(std::uint32_t, bsp_308g::input_endpoint&) const
    {
        return false;
    }
};

}
#endif

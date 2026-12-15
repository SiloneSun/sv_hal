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
    // 可选的准备阶段输入登记：仅传递媒体配置，不建立 sv/MI 连接。
    // 接收端自己维护输入规格；不支持延迟连接的节点保留默认拒绝。
    virtual bool prepare_input(std::uint32_t, const std::shared_ptr<sv::sv_port_out>&)
    { return false; }
    virtual bool release_input(std::uint32_t, const std::shared_ptr<sv::sv_port_out>&)
    { return false; }
    // 上游完成实际绑定后调用；此时下游已start，可执行依赖真实输入的校正。
    // 不建立或撤销连接；失败由上游停止源并交给pipeline恢复，不抛异常。
    virtual std::int8_t complete_input_binding(std::uint32_t)
    { return hal::CONTROL_OK; }
    // 失败时不修改 endpoint。
    virtual bool get_input_endpoint(std::uint32_t, bsp_308g::input_endpoint&) const
    {
        return false;
    }
};

}
#endif

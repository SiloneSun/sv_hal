#ifndef SIGMA_308_SCL_H
#define SIGMA_308_SCL_H

#include "hal/hal_scl.h"
#include "hal/hal_node_identity.h"
#include "sigma_308_endpoint.h"
#include <map>

namespace bsp_308g {
class nv12_pull;
class scl_instance;
}

namespace sv {
class sv_scl;
}

namespace hal_adaptor {
constexpr hal::node_id kRealtimeSclId = 0;
constexpr hal::node_id kRdmaSclId = 1;
// realtime 实例使用 HWSCL1/2；RDMA 实例使用 HWSCL0。
// 三个输出口独立缩放和裁切；端口用途及输出尺寸由 app 配置。
class sigma_308_scl final : public hal::hal_scl, public sigma_308_endpoint {
public:
    explicit sigma_308_scl(hal::node_id id = kRealtimeSclId);
    ~sigma_308_scl() override;
    std::int32_t get_output_capabilities(
        std::uint32_t port, hal::scl_output_capabilities& capabilities) const override;
    std::int32_t get_output_config(
        std::uint32_t port, hal::scl_output_config& config) const override;
    std::int32_t set_output_config(
        std::uint32_t port, const hal::scl_output_config& config) override;
    std::int8_t init() override;
    std::int8_t deinit() override;
    std::int8_t start() override;
    std::int8_t stop() override;
    std::int8_t start_with(sigma_308_element_control& control) override;
    std::int8_t stop_with(sigma_308_element_control& control) override;
    bool prepare_input(std::uint32_t index, const std::shared_ptr<sv::sv_port_out>& upstream) override;
    bool release_input(std::uint32_t index, const std::shared_ptr<sv::sv_port_out>& upstream) override;
    bool get_input_endpoint(std::uint32_t index, bsp_308g::input_endpoint& endpoint) const override;

protected:
    std::int32_t get_input_media_info(std::uint32_t index, hal::media_info& info) const override;
    std::int32_t get_output_media_info(std::uint32_t index, hal::media_info& info) const override;
    std::int8_t connect_next(hal::node& next, std::uint32_t out, std::uint32_t in) override;
    std::int8_t disconnect_next(hal::node& next, std::uint32_t out, std::uint32_t in) override;

private:
    std::int8_t check_start() const;
    std::int8_t start_inner(sigma_308_element_control* control);
    std::int8_t bind_input();
    // 逻辑上游；prepare 不伪造 BSP 输入连接，stop 后保留，release 清除。
    std::weak_ptr<sv::sv_port_out> m_prepared_input;
    std::int8_t start_pulls();
    std::int8_t stop_pulls();
    const hal::node_id m_id;
    const std::uint32_t m_output_count;
    std::shared_ptr<bsp_308g::scl_instance> m_resource;
    std::shared_ptr<sv::sv_scl> m_bsp;
    // key 为 SCL 输出口；多个软件下游复用同一个 pull 输出口。
    std::map<std::uint32_t, std::shared_ptr<bsp_308g::nv12_pull>> m_pulls;
    // BSP 创建时已启动 channel；与 HAL pipeline 的运行状态分开记录。
    bool m_channel_started = false;
    bool m_running = false;
};
}
#endif

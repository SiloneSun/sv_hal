#ifndef SIGMA_308_ISP_H
#define SIGMA_308_ISP_H

#include "hal/hal_isp.h"
#include "sigma_308_endpoint.h"
#include <map>
#include <vector>

namespace bsp_308g { class preview_isp; }

namespace hal_adaptor {
// 端口数量对应当前 BSP sv_isp 的 1 入 3 出；不是 HAL 对 ISP 的限制。
// 使用 ISP device 0、Sensor 0，不旋转，输入由 Sensor adaptor 在其 start 时实际连接。
class sigma_308_isp final : public hal::hal_isp, public sigma_308_endpoint {
public:
    sigma_308_isp() : hal_isp(1, kOutputCount) {}
    ~sigma_308_isp() override;
    int query_exposure(hal::exposure_status& value) const override;
    int set_auto_exposure(bool automatic) override;
    int set_exposure_time(std::uint32_t us) override;
    std::int8_t init() override;
    std::int8_t deinit() override;
    std::int8_t start() override;
    std::int8_t stop() override;
    std::int8_t start_with(sigma_308_element_control& control) override;
    std::int8_t stop_with(sigma_308_element_control& control) override;
    bool prepare_input(std::uint32_t index, const std::shared_ptr<sv::sv_port_out>& upstream) override;
    bool release_input(std::uint32_t index, const std::shared_ptr<sv::sv_port_out>& upstream) override;
    std::int8_t complete_input_binding(std::uint32_t index) override;
    bool get_input_endpoint(std::uint32_t index, bsp_308g::input_endpoint& endpoint) const override;

protected:
    std::int32_t get_input_media_info(std::uint32_t index, hal::media_info& info) const override;
    std::int32_t get_output_media_info(std::uint32_t index, hal::media_info& info) const override;
    std::int8_t connect_next(hal::node& next, std::uint32_t out, std::uint32_t in) override;
    std::int8_t disconnect_next(hal::node& next, std::uint32_t out, std::uint32_t in) override;

private:
    static constexpr std::uint32_t kOutputCount = 3;
    struct output_connection {
        hal::node* downstream;
        std::uint32_t output;
        std::uint32_t input;
    };
    bool has_output_users(std::uint32_t index) const;
    // 仅登记 HAL 已申请的逻辑关系；实际绑定由对应 SCL 的 start 建立。
    // 不拥有下游 HAL 节点；生命周期由同一个 pipeline 保证。
    std::vector<output_connection> m_connections;
    std::int8_t check_start() const;
    bool prepare_output(std::uint32_t index);
    std::shared_ptr<bsp_308g::preview_isp> m_bsp;
    // 逻辑输入登记，不伪造 sv_port_in::m_connect_port。
    std::weak_ptr<sv::sv_port_out> m_prepared_input;
    // 只登记被下游申请过的输出口；查询与清理不创建其他 BSP 端口。
    std::map<std::uint32_t, std::shared_ptr<sv::sv_port_out>> m_outputs;
    bool m_running = false;
    bool m_input_calibration_pending = false;
};
}
#endif

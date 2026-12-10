#ifndef SIGMA_308_ISP_H
#define SIGMA_308_ISP_H

#include "hal/hal_isp.h"
#include "sigma_308_endpoint.h"

namespace bsp_308g { class preview_isp; }

namespace hal_adaptor {
// 端口数量对应当前 BSP sv_isp 的 1 入 3 出；不是 HAL 对 ISP 的限制。
// 使用 ISP device 0、Sensor 0，统一旋转 180 度，输入由 Sensor adaptor 在其 start 时实际连接。
class sigma_308_isp final : public hal::hal_isp, public sigma_308_endpoint {
public:
    sigma_308_isp() : hal_isp(1, 3) {}
    ~sigma_308_isp() override;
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
    std::shared_ptr<bsp_308g::preview_isp> m_bsp;
    // 逻辑输入登记，不伪造 sv_port_in::m_connect_port。
    std::weak_ptr<sv::sv_port_out> m_prepared_input;
    bool m_running = false;
};
}
#endif

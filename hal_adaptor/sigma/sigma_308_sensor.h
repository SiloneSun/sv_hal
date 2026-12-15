#ifndef SIGMA_308_SENSOR_H
#define SIGMA_308_SENSOR_H

#include "hal/hal_sensor.h"
#include "sigma_308_endpoint.h"
#include <mutex>
#include <vector>

namespace sv {
class sv_vif;
}

namespace hal_adaptor {

// 使用 SEE0115 的 Sensor 0、VIF dev 0；未显式选择时保留档位 4、30fps。
// 控制操作由调用方串行执行；不可与 sv_stream_demo 同时占用同一硬件。
class sigma_308_sensor final : public hal::hal_sensor, public sigma_308_endpoint {
public:
    sigma_308_sensor() : hal_sensor(0, 1) {}
    ~sigma_308_sensor() override;
    std::int32_t get_supported_modes(std::vector<hal::sensor_mode>& modes) const override;
    std::int32_t set_mode(const hal::sensor_mode& mode) override;
    std::int32_t get_mode(hal::sensor_mode& mode) const override;
    std::int8_t init() override;
    std::int8_t deinit() override;
    std::int8_t start() override;
    std::int8_t stop() override;
    std::int8_t start_with(sigma_308_element_control& control) override;
    std::int8_t stop_with(sigma_308_element_control& control) override;
    std::int32_t set_exposure(std::uint32_t exposure_us) override;
    std::int32_t get_exposure(std::uint32_t& exposure_us) override;

protected:
    std::int32_t get_output_media_info(std::uint32_t index, hal::media_info& info) const override;
    std::int8_t connect_next(hal::node& next, std::uint32_t out, std::uint32_t in) override;
    std::int8_t disconnect_next(hal::node& next, std::uint32_t out, std::uint32_t in) override;

private:
    // 调用方持有 m_state_mutex；查询/选择不创建 VIF，也不改变硬件模式。
    std::int32_t query_selected_mode(hal::sensor_mode& mode) const;
    std::int8_t init_inner();
    std::int32_t reconfigure_mode(std::uint32_t index, std::uint32_t fps);
    bool source_is_detached() const;
    // 由公开入口持锁；逻辑登记和实际 sv 绑定分别维护。
    std::int8_t start_inner(sigma_308_element_control* control);
    std::int8_t stop_inner(sigma_308_element_control* control);
    void enable_source(sigma_308_element_control* control);
    struct output_connection {
        hal::node* downstream;
        std::uint32_t input;
        bsp_308g::input_endpoint target;
    };
    std::vector<output_connection> m_connections;
    mutable std::mutex m_state_mutex;
    std::uint32_t m_resolution_index = 4;
    std::uint32_t m_fps = 30;
    std::shared_ptr<sv::sv_vif> m_bsp;
    bool m_running = false;
    // 换档和旧模式恢复均失败时拒绝使用，必须先显式 deinit 再 init。
    bool m_mode_uncertain = false;
};

}
#endif

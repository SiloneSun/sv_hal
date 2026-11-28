#ifndef SIGMA_308_SENSOR_H
#define SIGMA_308_SENSOR_H

#include "hal/hal_sensor.h"
#include "sigma_308_endpoint.h"

namespace sv {
class sv_vif;
}

namespace hal_adaptor {

// 首版固定使用 SEE0115 的 Sensor 0、VIF dev 0、9:16 3K 档位 4。
// 控制操作由调用方串行执行；不可与 sv_stream_demo 同时占用同一硬件。
class sigma_308_sensor final : public hal::hal_sensor, public sigma_308_endpoint {
public:
    sigma_308_sensor() : hal_sensor(0, 1) {}
    ~sigma_308_sensor() override;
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
    std::shared_ptr<sv::sv_vif> m_bsp;
    bool m_running = false;
};

}
#endif

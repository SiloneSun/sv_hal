#ifndef SIGMA_308_LINUX_FB_H
#define SIGMA_308_LINUX_FB_H

#include "hal/hal_linux_fb.h"
#include "sigma_308_endpoint.h"

namespace bsp_308g {
class linux_fb;
}

namespace hal_adaptor {

class sigma_308_linux_fb final : public hal::hal_linux_fb, public sigma_308_endpoint {
public:
    sigma_308_linux_fb();
    ~sigma_308_linux_fb() override;
    std::int8_t init() override;
    std::int8_t deinit() override;
    std::int8_t start() override;
    std::int8_t stop() override;
    std::int32_t set_presentation_rotation(hal::display_rotation rotation) override;
    std::int32_t get_rotation(hal::display_rotation& rotation) const override;
    std::int32_t get_panel_size(hal::display_size& size) const override;
    std::int32_t get_recommended_input_size(hal::display_size& size) const override;
    std::int8_t start_with(sigma_308_element_control&) override;
    std::int8_t stop_with(sigma_308_element_control&) override;
    bool get_input_endpoint(std::uint32_t index, bsp_308g::input_endpoint& endpoint) const override;

protected:
    std::int32_t get_input_media_info(std::uint32_t index, hal::media_info& info) const override;

private:
    std::shared_ptr<bsp_308g::linux_fb> m_bsp;
    bool m_running = false;
};

}
#endif

#ifndef SIGMA_308_VENC_H
#define SIGMA_308_VENC_H

#include "hal/hal_venc.h"
#include "sigma_308_endpoint.h"

namespace sv { class sv_venc; }

namespace hal_adaptor {

// 控制操作由 pipeline/调用方串行执行；不在数据回调线程调用 stop。
class sigma_308_venc final : public hal::hal_venc, public sigma_308_endpoint {
public:
    sigma_308_venc() : hal_venc(1, 1) {}
    ~sigma_308_venc() override;
    std::int32_t get_supported_profiles(std::vector<hal::venc_profile>& profiles) const override;
    std::int32_t set_config(const hal::venc_config& config) override;
    std::int32_t request_keyframe() override;
    std::int8_t init() override;
    std::int8_t deinit() override;
    std::int8_t start() override;
    std::int8_t stop() override;
    std::int8_t start_with(sigma_308_element_control&) override;
    std::int8_t stop_with(sigma_308_element_control&) override;
    bool get_input_endpoint(std::uint32_t port, bsp_308g::input_endpoint& endpoint) const override;

protected:
    std::int32_t get_input_media_info(std::uint32_t port, hal::media_info& info) const override;
    std::int8_t connect_next(hal::node& next, std::uint32_t out, std::uint32_t in) override;
    std::int8_t disconnect_next(hal::node& next, std::uint32_t out, std::uint32_t in) override;

private:
    std::shared_ptr<sv::sv_venc> m_bsp;
    // 启动尝试前即置位，失败后也必须经过 stop 清理。
    bool m_active = false;
    hal::node* m_encoded_consumer = nullptr;
};

}
#endif

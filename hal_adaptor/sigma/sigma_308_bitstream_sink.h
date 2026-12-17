#ifndef SIGMA_308_BITSTREAM_SINK_H
#define SIGMA_308_BITSTREAM_SINK_H

#include "hal/hal_bitstream_sink.h"
#include "sigma_308_endpoint.h"

namespace bsp_308g { class bitstream_file; }

namespace hal_adaptor {

class sigma_308_bitstream_sink final : public hal::hal_bitstream_sink, public sigma_308_endpoint {
public:
    sigma_308_bitstream_sink() : hal_bitstream_sink(1, 0) {}
    ~sigma_308_bitstream_sink() override;
    std::int32_t set_path(const std::string& path) override;
    std::int32_t get_created_path(std::string& path) const override;
    std::int8_t init() override;
    std::int8_t deinit() override;
    std::int8_t start() override;
    std::int8_t stop() override;
    std::int8_t start_with(sigma_308_element_control&) override;
    std::int8_t stop_with(sigma_308_element_control&) override;
    bool get_input_endpoint(std::uint32_t index, bsp_308g::input_endpoint& endpoint) const override;
protected:
    std::int32_t get_input_media_info(std::uint32_t index, hal::media_info& info) const override;
private:
    std::shared_ptr<bsp_308g::bitstream_file> m_bsp;
    std::string m_path;
    // 包括启动/停止失败后尚须清理的状态，不仅代表正在写入。
    bool m_active = false;
};

}
#endif

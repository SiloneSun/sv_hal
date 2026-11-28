#ifndef SIGMA_308_FRAME_SINK_H
#define SIGMA_308_FRAME_SINK_H

#include "hal/hal_frame_sink.h"
#include "sigma_308_endpoint.h"

namespace sv {
class sv_render_file;
}

namespace hal_adaptor {

// 文件由 sv_render_file 持有，数据直接通过 BSP 软件回调写入。
// 生命周期操作由调用方串行执行；停止前，上游必须退出数据回调。
// init 与 set_path 均完成后打开文件（覆盖旧内容），deinit 时关闭。
// stop 后再次 start 继续写同一文件；换路径须先拆链并 deinit。
class sigma_308_frame_sink final : public hal::hal_frame_sink, public sigma_308_endpoint {
public:
    ~sigma_308_frame_sink() override;
    std::int32_t set_path(const std::string& path) override;
    std::int8_t init() override;
    std::int8_t deinit() override;
    std::int8_t start() override;
    std::int8_t stop() override;
    std::int8_t start_with(sigma_308_element_control& control) override;
    std::int8_t stop_with(sigma_308_element_control& control) override;
    bool get_input_endpoint(std::uint32_t index, bsp_308g::input_endpoint& endpoint) const override;

protected:
    std::int32_t get_input_media_info(std::uint32_t index, hal::media_info& info) const override;

private:
    std::int8_t prepare_file(const std::string& path);
    std::int8_t check_start() const;
    std::shared_ptr<sv::sv_render_file> m_bsp;
    std::string m_path;
    bool m_initialized = false;
    bool m_running = false;
};

}
#endif

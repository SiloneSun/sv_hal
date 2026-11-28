#ifndef BSP_308G_NV12_PULL_H
#define BSP_308G_NV12_PULL_H

#include "sv_custom_pull.h"
#include <array>
#include <cstdint>

namespace bsp_308g {

// 将 SCL 的带 stride 图像转为紧密排列的 NV12；每个硬件输出口一个实例。
// 控制操作串行执行；回调仅在 BSP 自己的取帧线程运行。
class nv12_pull final : public sv::sv_custom_pull {
public:
    nv12_pull(const std::string& name, std::uint32_t width, std::uint32_t height);
    ~nv12_pull() override;
    bool start_capture();
    bool stop_capture();

protected:
    mem_pool::buf_ptr process_buf(MI_SYS_BufInfo_t& info) override;

private:
    std::uint32_t m_width;
    std::uint32_t m_height;
    // 外部只得到 shared_ptr；在下游释放使用权前不复用该槽。
    std::array<mem_pool::buf_ptr, 15> m_buffers{};
    bool m_layout_warning = false;
    bool m_pool_warning = false;
};

}
#endif

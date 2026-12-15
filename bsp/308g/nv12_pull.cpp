#include "utils/logging.h"
#include "nv12_pull.h"
#include <limits>

namespace bsp_308g {

nv12_pull::nv12_pull(const std::string& name, std::uint32_t width, std::uint32_t height)
    : sv_custom_pull(name, 1, 1), m_width(width), m_height(height) {}

nv12_pull::~nv12_pull()
{
    // 必须在派生类成员析构之前等待虚函数回调退出。
    stop_capture();
}

bool nv12_pull::start_capture()
{
    if (m_started) { return true; }
    // 原 BSP start 未将 GetFd 错误向上传递；在本地派生类先检查。
    {
        std::lock_guard<std::mutex> lock(m_mutex_fd);
        if (m_fd == -1) {
            const auto status = MI_SYS_GetFd(&m_up_chnport, &m_fd);
            if (status != MI_SUCCESS || m_fd < 0) {
                SV_LOG_ERROR("bsp.pull", "308G pull: GetFd failed, status=0x%x", status);
                m_fd = -1;
                return false;
            }
        }
    }
    return sv_custom_pull::start();
}

bool nv12_pull::stop_capture()
{
    // 原 BSP 已有此接口：等待在途回调、归还硬件 buffer，再关闭 fd。
    return stop_and_drain();
}

mem_pool::buf_ptr nv12_pull::process_buf(MI_SYS_BufInfo_t& info)
{
    const auto& frame = info.stFrameData;
    const std::uint64_t length = static_cast<std::uint64_t>(m_width) * m_height * 3 / 2;
    if (info.eBufType != E_MI_SYS_BUFDATA_FRAME ||
        frame.ePixelFormat != E_MI_SYS_PIXEL_FRAME_YUV_SEMIPLANAR_420 ||
        frame.eCompressMode != E_MI_SYS_COMPRESS_MODE_NONE ||
        frame.eTileMode != E_MI_SYS_FRAME_TILE_MODE_NONE ||
        frame.ePhylayoutType != NORMAL_FRAME_DATA ||
        !m_width || !m_height || m_width % 2 || m_height % 2 ||
        frame.u16Width < m_width || frame.u16Height < m_height ||
        !frame.pVirAddr[0] || !frame.pVirAddr[1] ||
        frame.u32Stride[0] < m_width || frame.u32Stride[1] < m_width ||
        length > static_cast<std::uint64_t>(std::numeric_limits<int>::max())) {
        if (!m_layout_warning) {
            SV_LOG_WARN("bsp.pull", "308G pull: unsupported NV12 layout; dropping frame");
            m_layout_warning = true;
        }
        return nullptr;
    }

    mem_pool::buf_ptr buffer;
    for (auto& slot : m_buffers) {
        if (!slot) { slot = mem_pool::get_buffer_node(m_strname); }
        if (slot.use_count() == 1) { buffer = slot; break; }
    }
    if (!buffer) {
        if (!m_pool_warning) {
            SV_LOG_WARN("bsp.pull", "308G pull: all 15 buffers in use; dropping new frames");
            m_pool_warning = true;
        }
        return nullptr;
    }
    // 只在容量不足时扩容，再清空长度并逐行追加，避免额外整帧中转拷贝。
    if (buffer->get_capacity() < static_cast<int>(length)) {
        buffer->set_data(nullptr, static_cast<int>(length));
    }
    buffer->set_data(nullptr, 0);
    const auto* y = static_cast<const std::uint8_t*>(frame.pVirAddr[0]);
    const auto* uv = static_cast<const std::uint8_t*>(frame.pVirAddr[1]);
    for (std::uint32_t row = 0; row < m_height; ++row) {
        buffer->append_data(y + static_cast<std::size_t>(row) * frame.u32Stride[0], m_width);
    }
    for (std::uint32_t row = 0; row < m_height / 2; ++row) {
        buffer->append_data(uv + static_cast<std::size_t>(row) * frame.u32Stride[1], m_width);
    }
    auto* extra = reinterpret_cast<sv::ext64byte*>(buffer->get_ext64byte());
    *extra = {};
    extra->timestamp = info.u64Pts;
    extra->major_type = m_major_type;
    extra->subtype = sv::subtype_yuv420;
    extra->info.v.rc.w = m_width;
    extra->info.v.rc.h = m_height;
    return buffer;
}

}

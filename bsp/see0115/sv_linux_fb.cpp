#include "sv_linux_fb.h"
#include "sv_common_def.h"
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
namespace see0115 {
sv_linux_fb::sv_linux_fb(const std::string& name) : sv_element_customize(name, 1, 0) {}
sv_linux_fb::~sv_linux_fb() { close_device(); }
void sv_linux_fb::report_error(const char* operation)
{
    if (!m_failed.exchange(true)) { LOGE("hal framebuffer: %s failed, errno=%d", operation, errno); }
    return;
}
bool sv_linux_fb::open_device(const std::string& path)
{
    if (m_fd >= 0) { return false; }
    m_fd = ::open(path.c_str(), O_RDWR | O_CLOEXEC);
    if (m_fd < 0 || ioctl(m_fd, FBIOGET_FSCREENINFO, &m_fix) < 0 ||
        ioctl(m_fd, FBIOGET_VSCREENINFO, &m_var) < 0) {
        report_error("open/get screen info"); close_device(); return false;
    }
    // SEE0115 portrait BGR666 in three bytes. Refuse other driver layouts.
    if (m_var.xres != 170 || m_var.yres != 320 || m_var.bits_per_pixel != 24 ||
        m_var.xoffset != 0 || m_var.xres_virtual < m_var.xres ||
        m_var.yres_virtual < 2 * m_var.yres || m_fix.line_length < m_var.xres * 3 ||
        m_fix.smem_len < std::size_t(m_fix.line_length) * m_var.yres * 2) {
        report_error("unsupported geometry (requires 170x320 BGR666 double buffer)");
        close_device(); return false;
    }
    void* mapped = mmap(nullptr, m_fix.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, m_fd, 0);
    if (mapped == MAP_FAILED) { report_error("mmap"); close_device(); return false; }
    m_map = static_cast<std::uint8_t*>(mapped);
    m_submitted.store(0); m_failed.store(false);
    return true;
}
void sv_linux_fb::close_device()
{
    if (m_map) { munmap(m_map, m_fix.smem_len); m_map = nullptr; }
    if (m_fd >= 0) { ::close(m_fd); m_fd = -1; }
    return;
}
void sv_linux_fb::data_cb_custom(int port, mem_pool::buf_ptr buf)
{
    if (port != 0 || !buf || !m_map) { return; }
    if (!buf->get_data() || buf->get_len() < sizeof(sv::phy_buf_info)) { report_error("short frame descriptor"); return; }
    const auto* descriptor = reinterpret_cast<const sv::phy_buf_info*>(buf->get_data());
    // SCL may retain frames produced before IQ/calibration was ready.
    if (descriptor->info.u64Pts < m_min_pts.load()) { return; }
    const auto& frame = descriptor->info.stFrameData;
    const unsigned width = frame.u16Width, height = frame.u16Height;
    if (descriptor->info.eBufType != E_MI_SYS_BUFDATA_FRAME ||
        frame.ePixelFormat != E_MI_SYS_PIXEL_FRAME_YUV_SEMIPLANAR_420 ||
        frame.ePhylayoutType != NORMAL_FRAME_DATA ||
        frame.eTileMode != E_MI_SYS_FRAME_TILE_MODE_NONE ||
        frame.eCompressMode != E_MI_SYS_COMPRESS_MODE_NONE ||
        width != 176 || height != 304 || !frame.pVirAddr[0] || !frame.pVirAddr[1] ||
        frame.u32Stride[0] < width || frame.u32Stride[1] < width) {
        report_error("invalid NV12 descriptor"); return;
    }
    fb_var_screeninfo current{};
    if (ioctl(m_fd, FBIOGET_VSCREENINFO, &current) < 0) { report_error("get current page"); return; }
    if (current.xres != m_var.xres || current.yres != m_var.yres ||
        current.bits_per_pixel != m_var.bits_per_pixel || current.xoffset != 0 ||
        (current.yoffset != 0 && current.yoffset != m_var.yres)) {
        report_error("display geometry changed"); return;
    }
    m_var.yoffset = current.yoffset == 0 ? m_var.yres : 0;
    const std::size_t offset = std::size_t(m_var.yoffset) * m_fix.line_length;
    const std::size_t bytes = std::size_t(m_var.yres) * m_fix.line_length;
    if (offset > m_fix.smem_len || bytes > m_fix.smem_len - offset) { report_error("page bounds"); return; }
    auto* page = m_map + offset;
    std::memset(page, 0, bytes); // Never overwrite the currently scanned page.
    // Fit to portrait panel, even dimensions/offsets, matching ordinary preview.
    const unsigned fit_w = m_var.xres & ~1U;
    const unsigned fit_h = ((height * fit_w + width / 2) / width) & ~1U;
    const unsigned left = ((m_var.xres - fit_w) / 2) & ~1U;
    const unsigned top = ((m_var.yres - fit_h) / 2) & ~1U;
    const auto* y_plane = static_cast<const std::uint8_t*>(frame.pVirAddr[0]);
    const auto* uv_plane = static_cast<const std::uint8_t*>(frame.pVirAddr[1]);
    const auto clip = [](int value) { return static_cast<std::uint8_t>(std::max(0, std::min(255, value)) & 0xfc); };
    for (unsigned y = 0; y < fit_h; ++y) {
        // Panel is mounted upside down: ordinary SEE0115 portrait rotates 180 degrees.
        const unsigned sy = height - 1 - y * height / fit_h;
        auto* dst = page + (top + y) * m_fix.line_length + left * 3;
        for (unsigned x = 0; x < fit_w; ++x) {
            const unsigned sx = width - 1 - x * width / fit_w;
            const int luma = std::max(0, int(y_plane[sy * frame.u32Stride[0] + sx]) - 16);
            const auto* uv = uv_plane + (sy / 2) * frame.u32Stride[1] + (sx & ~1U);
            const int u = int(uv[0]) - 128, v = int(uv[1]) - 128;
            dst[x * 3] = clip((298 * luma + 516 * u + 128) >> 8);
            dst[x * 3 + 1] = clip((298 * luma - 100 * u - 208 * v + 128) >> 8);
            dst[x * 3 + 2] = clip((298 * luma + 409 * v + 128) >> 8);
        }
    }
    m_var.activate = FB_ACTIVATE_NOW;
    if (ioctl(m_fd, FBIOPAN_DISPLAY, &m_var) < 0) { report_error("pan display"); return; }
    m_submitted.fetch_add(1);
    return;
}
}

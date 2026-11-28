#include "linux_fb.h"
#include "rgb_utils.h"
// 显示设备及 BGR666 约定参考 sv_stream_demo/camera/fb/sv_linux_fb.cpp。
// 本类独立实现资源和线程管理，不引入原模块的项目 IPC 逻辑。
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <utility>

namespace bsp_308g {

linux_fb::linux_fb(const std::string& name, const std::string& path)
    : sv_element_customize(name, 1, 0), m_path(path) {}

linux_fb::~linux_fb()
{
    stop();
    deinit();
}

bool linux_fb::geometry_valid(const fb_var_screeninfo& variable) const
{
    // 面板采用 SEE0115 的 BGR666 三字节存储；不在此修改驱动显示模式。
    const std::uint64_t row_bytes = static_cast<std::uint64_t>(variable.xres) * 3;
    const std::uint64_t page_bytes = static_cast<std::uint64_t>(variable.yres) * m_fixed.line_length;
    const std::uint64_t offset = static_cast<std::uint64_t>(variable.yoffset) * m_fixed.line_length;
    return variable.bits_per_pixel == 24 && variable.xres && variable.yres &&
           variable.xoffset == 0 && variable.xres_virtual >= variable.xres &&
           variable.yoffset <= variable.yres_virtual &&
           variable.yres <= variable.yres_virtual - variable.yoffset &&
           row_bytes <= m_fixed.line_length && offset <= m_fixed.smem_len &&
           page_bytes <= m_fixed.smem_len - offset;
}

bool linux_fb::init()
{
    if (m_mapping) { return true; }
    if (m_fd >= 0) { return false; }
    m_fd = ::open(m_path.c_str(), O_RDWR | O_CLOEXEC);
    if (m_fd < 0) {
        LOGD("308G fb: open '%s' failed: %s", m_path.c_str(), std::strerror(errno));
        return false;
    }
    if (::ioctl(m_fd, FBIOGET_FSCREENINFO, &m_fixed) < 0 ||
        ::ioctl(m_fd, FBIOGET_VSCREENINFO, &m_variable) < 0 ||
        !geometry_valid(m_variable)) {
        LOGD("308G fb: failed to query supported 24-bit framebuffer geometry");
        deinit();
        return false;
    }
    void* mapping = ::mmap(nullptr, m_fixed.smem_len, PROT_READ | PROT_WRITE,
                           MAP_SHARED, m_fd, 0);
    if (mapping == MAP_FAILED) {
        LOGD("308G fb: mmap failed: %s", std::strerror(errno));
        deinit();
        return false;
    }
    m_mapping = static_cast<std::uint8_t*>(mapping);
    LOGD("308G fb: %ux%u, virtual=%ux%u, stride=%u", m_variable.xres,
         m_variable.yres, m_variable.xres_virtual, m_variable.yres_virtual, m_fixed.line_length);
    return true;
}

bool linux_fb::deinit()
{
    if (m_thread.joinable() || get_inport(0)->is_connected()) { return false; }
    bool success = true;
    if (m_mapping) {
        if (::munmap(m_mapping, m_fixed.smem_len) != 0) { success = false; }
        m_mapping = nullptr;
    }
    if (m_fd >= 0) {
        if (::close(m_fd) != 0) { success = false; }
        m_fd = -1;
    }
    m_converted.clear();
    return success;
}

bool linux_fb::can_connected(std::shared_ptr<sv::sv_port_out> up,
                             std::shared_ptr<sv::sv_port_in> down)
{
    (void)down;
    if (!m_mapping || !up || up->get_subtype() != sv::subtype_yuv420) { return false; }
    const auto info = up->get_mediainfo();
    if (!info || info->v.rc.w <= 0 || info->v.rc.h <= 0 ||
        info->v.rc.w % 2 || info->v.rc.h % 2) { return false; }
    const auto width = static_cast<std::uint32_t>(info->v.rc.w);
    const auto height = static_cast<std::uint32_t>(info->v.rc.h);
    // 原图能放入屏幕则居中；横向显存容纳竖图时顺时针旋转，不做缩放。
    if (!((width <= m_variable.xres && height <= m_variable.yres) ||
          (height <= m_variable.xres && width <= m_variable.yres))) { return false; }
    m_width = width;
    m_height = height;
    return true;
}

bool linux_fb::start()
{
    if (m_thread.joinable()) { return true; }
    if (!m_mapping || !get_inport(0)->is_connected() || !m_width || !m_height) { return false; }
    {
        std::lock_guard<std::mutex> lock(m_queue_mutex);
        m_queue.clear();
        m_accepting = true;
    }
    try { m_thread = std::thread(&linux_fb::display_loop, this); }
    catch (...) {
        std::lock_guard<std::mutex> lock(m_queue_mutex);
        m_accepting = false;
        LOGD("308G fb: failed to create display thread");
        return false;
    }
    return sv::sv_element::start();
}

bool linux_fb::stop()
{
    {
        std::lock_guard<std::mutex> lock(m_queue_mutex);
        m_accepting = false;
    }
    m_ready.notify_all();
    // 排空已经接收的图像；join 完成后才允许释放显存。
    if (m_thread.joinable()) { m_thread.join(); }
    return sv::sv_element::stop();
}

void linux_fb::data_cb_custom(int port, mem_pool::buf_ptr buffer)
{
    (void)port;
    const std::uint64_t length = static_cast<std::uint64_t>(m_width) * m_height * 3 / 2;
    if (!buffer || buffer->get_len() < 0 ||
        static_cast<std::uint64_t>(buffer->get_len()) != length) { return; }
    {
        std::lock_guard<std::mutex> lock(m_queue_mutex);
        if (!m_accepting || m_queue.size() >= 3) { return; }
        m_queue.push_back(std::move(buffer));
    }
    m_ready.notify_one();
    return;
}

void linux_fb::display_loop()
{
    while (true) {
        mem_pool::buf_ptr buffer;
        {
            std::unique_lock<std::mutex> lock(m_queue_mutex);
            m_ready.wait(lock, [this] { return !m_accepting || !m_queue.empty(); });
            if (m_queue.empty()) { break; }
            buffer = std::move(m_queue.front());
            m_queue.pop_front();
        }
        try {
            if (!display(buffer)) { LOGD("308G fb: frame display failed"); }
        } catch (...) { LOGD("308G fb: frame conversion failed"); }
    }
    return;
}

bool linux_fb::display(const mem_pool::buf_ptr& buffer)
{
    // 复用 SEE0115 的颜色转换；目标 vector 保留容量供后续帧复用。
    if (colorFormatConvert(reinterpret_cast<const char*>(buffer->get_data()), m_width,
                           m_height, m_width, sv::subtype_yuv420, m_converted,
                           sv::subtype_bgr666_24b) != 0 ||
        m_converted.size() != static_cast<std::size_t>(m_width) * m_height * 3) { return false; }
    fb_var_screeninfo variable{};
    if (::ioctl(m_fd, FBIOGET_VSCREENINFO, &variable) < 0 || !geometry_valid(variable) ||
        variable.xres != m_variable.xres || variable.yres != m_variable.yres) { return false; }
    // 双页时只修改未显示页；单页时直接写当前页。
    const std::uint64_t page_bytes = static_cast<std::uint64_t>(variable.yres) * m_fixed.line_length;
    if (static_cast<std::uint64_t>(variable.yres) * 2 <= variable.yres_virtual &&
        page_bytes * 2 <= m_fixed.smem_len) {
        variable.yoffset = variable.yoffset == 0 ? variable.yres : 0;
    }
    auto* page = m_mapping + static_cast<std::size_t>(variable.yoffset) * m_fixed.line_length;
    std::memset(page, 0, static_cast<std::size_t>(page_bytes));
    const bool rotate = m_width > variable.xres || m_height > variable.yres;
    const auto display_width = rotate ? m_height : m_width;
    const auto display_height = rotate ? m_width : m_height;
    const auto left = (variable.xres - display_width) / 2;
    const auto top = (variable.yres - display_height) / 2;
    for (std::uint32_t y = 0; y < m_height; ++y) {
        for (std::uint32_t x = 0; x < m_width; ++x) {
            const auto dx = left + (rotate ? m_height - 1 - y : x);
            const auto dy = top + (rotate ? x : y);
            const auto* source = m_converted.data() + (static_cast<std::size_t>(y) * m_width + x) * 3;
            auto* target = page + static_cast<std::size_t>(dy) * m_fixed.line_length + dx * 3;
            std::memcpy(target, source, 3);
        }
    }
    variable.activate = FB_ACTIVATE_NOW;
    if (::ioctl(m_fd, FBIOPAN_DISPLAY, &variable) < 0) { return false; }
    return true;
}

}

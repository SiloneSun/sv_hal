#include "utils/logging.h"
#include "linux_fb.h"
#include "preview_layout.h"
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
        SV_LOG_ERROR("bsp.fb", "308G fb: open '%s' failed: %s", m_path.c_str(), std::strerror(errno));
        return false;
    }
    if (::ioctl(m_fd, FBIOGET_FSCREENINFO, &m_fixed) < 0 ||
        ::ioctl(m_fd, FBIOGET_VSCREENINFO, &m_variable) < 0 ||
        !geometry_valid(m_variable)) {
        SV_LOG_ERROR("bsp.fb", "308G fb: failed to query supported 24-bit framebuffer geometry");
        deinit();
        return false;
    }
    void* mapping = ::mmap(nullptr, m_fixed.smem_len, PROT_READ | PROT_WRITE,
                           MAP_SHARED, m_fd, 0);
    if (mapping == MAP_FAILED) {
        SV_LOG_ERROR("bsp.fb", "308G fb: mmap failed: %s", std::strerror(errno));
        deinit();
        return false;
    }
    m_mapping = static_cast<std::uint8_t*>(mapping);
    SV_LOG_INFO("bsp.fb", "308G fb: %ux%u, virtual=%ux%u, stride=%u", m_variable.xres,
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
    // 原图能放入屏幕则居中；交换宽高后能放入时逆时针旋转，不做缩放。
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
        m_first_received_pending = m_recovery_armed;
        m_first_submitted_pending = m_recovery_armed;
        m_recovery_armed = false;
    }
    try { m_thread = std::thread(&linux_fb::display_loop, this); }
    catch (...) {
        std::lock_guard<std::mutex> lock(m_queue_mutex);
        m_accepting = false;
        // 未启动成功，保留原恢复编号和起点供后续重试。
        m_recovery_armed = m_first_received_pending || m_first_submitted_pending;
        m_first_received_pending = false;
        m_first_submitted_pending = false;
        SV_LOG_ERROR("bsp.fb", "308G fb: failed to create display thread");
        return false;
    }
    return sv::sv_element::start();
}

bool linux_fb::stop()
{
    {
        std::lock_guard<std::mutex> lock(m_queue_mutex);
        if (m_accepting) {
            ++m_recovery_id;
            m_recovery_begin = std::chrono::steady_clock::now();
            m_recovery_armed = true;
            log_recovery_frame("stopped");
        }
        m_accepting = false;
        // stop仍排空旧队列，旧帧不能被记成下一次start的恢复帧。
        m_first_received_pending = false;
        m_first_submitted_pending = false;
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
        if (m_first_received_pending) {
            log_recovery_frame("first_received");
            m_first_received_pending = false;
        }
    }
    m_ready.notify_one();
    return;
}

void linux_fb::display_loop()
{
    while (true) {
        mem_pool::buf_ptr buffer;
        std::uint64_t recovery_id = 0;
        {
            std::unique_lock<std::mutex> lock(m_queue_mutex);
            m_ready.wait(lock, [this] { return !m_accepting || !m_queue.empty(); });
            if (m_queue.empty()) { break; }
            buffer = std::move(m_queue.front());
            m_queue.pop_front();
            recovery_id = m_recovery_id;
        }
        try {
            if (!display(buffer)) { SV_LOG_ERROR("bsp.fb", "308G fb: frame display failed"); }
            else {
                std::lock_guard<std::mutex> lock(m_queue_mutex);
                if (m_accepting && m_first_submitted_pending && recovery_id == m_recovery_id) {
                    log_recovery_frame("first_submitted");
                    m_first_submitted_pending = false;
                }
            }
        } catch (...) { SV_LOG_ERROR("bsp.fb", "308G fb: frame conversion failed"); }
    }
    return;
}

void linux_fb::log_recovery_frame(const char* stage) const
{
    // 调用方持队列锁。submitted仅表示写显存及FBIOPAN_DISPLAY成功，
    // 不代表面板已完成扫描；steady_clock不受系统校时影响。
    const auto now = std::chrono::steady_clock::now();
    const auto monotonic_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - m_recovery_begin).count();
    SV_LOG_INFO("bsp.fb", "308G fb: recovery=%llu stage=%s mono_ms=%lld since_fb_stop_ms=%lld size=%ux%u",
         static_cast<unsigned long long>(m_recovery_id), stage, static_cast<long long>(monotonic_ms),
         static_cast<long long>(elapsed_ms), m_width, m_height);
    return;
}

bool linux_fb::set_presentation_rotation(unsigned rotation)
{
    if (rotation != 0 && rotation != 90 && rotation != 180 && rotation != 270) { return false; }
    m_presentation_rotation.store(static_cast<int>(rotation));
    return true;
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
    const int requested = m_presentation_rotation.load();
    if (requested >= 0) {
        preview_layout layout;
        if (!fit_preview(m_width, m_height, variable.xres, variable.yres,
                         static_cast<unsigned>(requested), layout)) { return false; }
        for (std::uint32_t y = 0; y < layout.height; ++y) {
            for (std::uint32_t x = 0; x < layout.width; ++x) {
                std::uint32_t sx, sy;
                if (!preview_source_pixel(layout, x, y, sx, sy)) { return false; }
                const auto* source = m_converted.data() + (static_cast<std::size_t>(sy) * m_width + sx) * 3;
                auto* target = page + static_cast<std::size_t>(layout.top + y) * m_fixed.line_length +
                    static_cast<std::size_t>(layout.left + x) * 3;
                std::memcpy(target, source, 3);
            }
        }
    } else {
        // 无呈现控制的旧调用方保持原行为，不擅自改变图像方向。
        const bool rotate = m_width > variable.xres || m_height > variable.yres;
        const auto display_width = rotate ? m_height : m_width;
        const auto display_height = rotate ? m_width : m_height;
        const auto left = (variable.xres - display_width) / 2;
        const auto top = (variable.yres - display_height) / 2;
        for (std::uint32_t y = 0; y < m_height; ++y) {
            for (std::uint32_t x = 0; x < m_width; ++x) {
                const auto dx = left + (rotate ? y : x);
                const auto dy = top + (rotate ? m_width - 1 - x : y);
                const auto* source = m_converted.data() + (static_cast<std::size_t>(y) * m_width + x) * 3;
                auto* target = page + static_cast<std::size_t>(dy) * m_fixed.line_length + dx * 3;
                std::memcpy(target, source, 3);
            }
        }
    }
    variable.activate = FB_ACTIVATE_NOW;
    if (::ioctl(m_fd, FBIOPAN_DISPLAY, &variable) < 0) { return false; }
    return true;
}

}

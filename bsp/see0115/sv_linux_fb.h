#pragma once
#include "sv_element_customize.h"
#include <linux/fb.h>
#include <atomic>
#include <string>
namespace see0115 {
// Only accepts reference-counted sv::phy_buf_info (NV12). Rendering is synchronous.
class sv_linux_fb final : public sv::sv_element_customize {
public:
    explicit sv_linux_fb(const std::string& name);
    ~sv_linux_fb() override;
    bool open_device(const std::string& path);
    void close_device(); // Caller must drain the upstream pull first.
    std::uint64_t submitted_frames() const { return m_submitted.load(); }
    void set_min_pts(std::uint64_t pts) { m_min_pts.store(pts); return; }
    bool failed() const { return m_failed.load(); }
protected:
    void data_cb_custom(int port, mem_pool::buf_ptr buf) override;
private:
    void report_error(const char* operation);
    int m_fd = -1;
    std::uint8_t* m_map = nullptr;
    fb_fix_screeninfo m_fix{};
    fb_var_screeninfo m_var{};
    std::atomic<std::uint64_t> m_submitted{0};
    std::atomic<std::uint64_t> m_min_pts{0};
    std::atomic<bool> m_failed{false};
};
}

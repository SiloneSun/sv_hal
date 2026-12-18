#ifndef BSP_308G_LINUX_FB_H
#define BSP_308G_LINUX_FB_H

#include "sv_element_customize.h"
#include <condition_variable>
#include <deque>
#include <linux/fb.h>
#include <thread>
#include <chrono>
#include <atomic>

namespace bsp_308g {

// SEE0115 的 /dev/fb0：接收紧密排列 NV12，转换为 BGR666 后写入显存。
// 生命周期操作串行执行；stop 前，上游必须停止并等待数据回调退出。
class linux_fb final : public sv::sv_element_customize {
public:
    explicit linux_fb(const std::string& name, const std::string& path = "/dev/fb0");
    ~linux_fb() override;
    bool init();
    bool deinit();
    bool set_presentation_rotation(unsigned rotation);
    // 本地 BSP 提供返回结果的启停入口，adaptor 可直接反馈线程启动失败。
    bool start() override;
    bool stop() override;

protected:
    bool can_connected(std::shared_ptr<sv::sv_port_out> up,
                       std::shared_ptr<sv::sv_port_in> down) override;
    void data_cb_custom(int port, mem_pool::buf_ptr buffer) override;

private:
    void display_loop();
    bool display(const mem_pool::buf_ptr& buffer);
    bool geometry_valid(const fb_var_screeninfo& variable) const;
    void log_recovery_frame(const char* stage) const;
    // 每帧只读取一次；App设置不与像素写入竞争，不停显示线程。
    std::atomic<int> m_presentation_rotation{-1}; // -1保留未设置时的旧呈现策略。
    std::string m_path;
    int m_fd = -1;
    std::uint8_t* m_mapping = nullptr;
    fb_fix_screeninfo m_fixed{};
    fb_var_screeninfo m_variable{};
    std::uint32_t m_width = 0;
    std::uint32_t m_height = 0;
    std::mutex m_queue_mutex;
    std::condition_variable m_ready;
    std::deque<mem_pool::buf_ptr> m_queue;
    std::thread m_thread;
    bool m_accepting = false;
    // 全部由队列锁保护；只有stop后再次start才记录恢复首帧。
    std::uint64_t m_recovery_id = 0;
    std::chrono::steady_clock::time_point m_recovery_begin;
    bool m_recovery_armed = false;
    bool m_first_received_pending = false;
    bool m_first_submitted_pending = false;
    std::vector<std::uint8_t> m_converted;
};

}
#endif

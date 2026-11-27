#ifndef BSP_TEST_ISP_H
#define BSP_TEST_ISP_H

#include "node.h"

namespace test_bsp {

// 软件测试 ISP：只透传帧，不处理像素，不分配图像缓冲或创建线程。
class isp final : public node {
public:
    isp() : node(true, true) {}
    int init() override;
    int deinit() override;
    int start() override;
    int stop() override;
    int get_output_media_info(std::uint32_t port_index, media_info& info) const override;
    bool data_callback(const frame& value) override;

private:
    // 上游线程同步转发；stop 获取同一把锁，等待正在执行的转发结束。
    // 生命周期操作由调用者串行执行，stop 应按上游到下游的顺序调用。
    mutable std::mutex m_mutex;
    bool m_initialized=false;
    bool m_running=false;
};

}
#endif

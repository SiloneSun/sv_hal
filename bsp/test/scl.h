#ifndef BSP_TEST_SCL_H
#define BSP_TEST_SCL_H

#include "node.h"

namespace test_bsp {

// 软件测试 SCL：首版只透传，不缩放，不分配图像缓冲或创建线程。
class scl final : public node {
public:
    scl() : node(true, true) {}
    int init() override;
    int deinit() override;
    int start() override;
    int stop() override;
    int get_output_media_info(std::uint32_t port_index, media_info& info) const override;
    bool data_callback(const frame& value) override;

private:
    // 上游线程同步转发；stop 等待当前转发结束。
    // 生命周期操作由调用者串行执行，停止顺序应从上游到下游。
    mutable std::mutex m_mutex;
    bool m_initialized=false;
    bool m_running=false;
};

}
#endif

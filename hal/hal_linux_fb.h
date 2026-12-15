#ifndef HAL_LINUX_FB_H
#define HAL_LINUX_FB_H

#include "hal_display.h"

namespace hal {

// Linux framebuffer 显示节点，与文件保存节点独立。
// App 通过 pipeline 绑定输入，并使用 node 的公共生命周期接口。
// 设备路径、显存格式、转换及翻页方式由具体 adaptor/BSP 实现。
class hal_linux_fb : public hal_display {
public:
    ~hal_linux_fb() override = default;

protected:
    // 端口数量由 adaptor 根据实际平台能力传入。
    hal_linux_fb(std::uint32_t inputs, std::uint32_t outputs) : hal_display(inputs, outputs) {}
};

}
#endif

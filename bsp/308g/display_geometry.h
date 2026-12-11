#ifndef BSP_308G_DISPLAY_GEOMETRY_H
#define BSP_308G_DISPLAY_GEOMETRY_H

#include <cstdint>

namespace bsp_308g {

struct display_geometry {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

// 本板 framebuffer 可见区域对应面板正常方向的像素尺寸，驱动模式不随
// 屏幕开关旋转。独立打开设备查询，不读写 linux_fb 对象的资源或状态。
// 不使用虚拟尺寸、行跨度或毫米尺寸；失败保持输出不变。
bool query_panel_geometry(display_geometry& geometry, const char* path = "/dev/fb0");

}
#endif

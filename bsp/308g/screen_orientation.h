#ifndef BSP_308G_SCREEN_ORIENTATION_H
#define BSP_308G_SCREEN_ORIENTATION_H

namespace bsp_308g {

enum class screen_orientation { portrait, landscape };
enum class orientation_query_result { ok, unsupported, failed };

inline constexpr char kLcdSwitchStatePath[] =
    "/sys/devices/platform/soc/soc:gpio_keys/LcdSwitch_state";

// 实时读取屏幕开关；每次调用独立打开文件，不依赖 framebuffer 生命周期。
// 板端实测：驱动值 0 为竖屏、1 为横屏；失败不修改输出，不引用 HAL 类型。
// path 默认指向板端驱动节点，测试可传入临时文件。
orientation_query_result query_screen_orientation(
    screen_orientation& orientation, const char* path = kLcdSwitchStatePath);

}
#endif

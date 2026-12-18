#ifndef HAL_DISPLAY_H
#define HAL_DISPLAY_H

#include "hal_base_node.h"

namespace hal {

struct display_size {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

// 相对于面板约定的正常方向，顺时针计算；不表示上游图像的旋转配置。
enum class display_rotation : std::uint32_t {
    ROTATION_0 = 0,
    ROTATION_90 = 90,
    ROTATION_180 = 180,
    ROTATION_270 = 270
};

// 通用显示能力，不依赖 Linux framebuffer 或具体平台。
// 查询由 adaptor/BSP 实现，不会修改 SCL、连接关系或启停状态。
class hal_display : public node {
public:
    ~hal_display() override = default;

    // 节点初始化后可查询，运行时也可查询；平台可以支持更早查询。
    // 所有查询成功时替换输出，失败时保持输出不变。
    // 成功返回的尺寸必须非零。查询结果只代表调用时的状态快照，
    // 多次查询之间方向可能变化，不承诺多个接口返回同一时刻的状态。

    // 面板自身的像素分辨率，不随当前旋转方向交换宽高。
    virtual std::int32_t get_panel_size(display_size&) const
    { return CONTROL_UNSUPPORTED; }

    // 成功时输出当前实际方向，不能用默认 0 度伪装查询成功。
    // UNSUPPORTED 只表示不能查询，不代表屏幕物理上不可旋转。
    // 支持查询但本次读取失败时返回其他错误，不能返回 UNSUPPORTED。
    // App 对不支持的实现使用默认方向；暂时失败则保留配置并稍后重试。
    virtual std::int32_t get_rotation(display_rotation&) const
    { return CONTROL_UNSUPPORTED; }

    // 按当前方向、显示区域和平台限制给出的输入图像尺寸建议。
    // 建议不等于当前输入尺寸，也不保证上游 SCL 支持此尺寸；
    // App 须核对上游能力，并负责协调配置、停启及失败恢复。
    // 实际输入尺寸继续通过输入 port 的 media_info 查询。
    virtual std::int32_t get_recommended_input_size(display_size&) const
    { return CONTROL_UNSUPPORTED; }

    // 只改变显示端呈现：按方向等比例内接、居中留黑，不改上游媒体或编码配置。
    // 允许运行中调用，实现负责与显示线程同步；失败保留原呈现。
    virtual std::int32_t set_presentation_rotation(display_rotation)
    { return CONTROL_UNSUPPORTED; }

protected:
    hal_display(std::uint32_t inputs, std::uint32_t outputs) : node(inputs, outputs) {}
};

}
#endif

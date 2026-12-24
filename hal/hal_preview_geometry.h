#ifndef HAL_PREVIEW_GEOMETRY_H
#define HAL_PREVIEW_GEOMETRY_H
#include "hal_display.h"
#include "hal_sensor.h"
#include "hal_scl.h"
#include <algorithm>
#include <numeric>
namespace hal {
// 纯尺寸计算，不读取设备、不创建节点；失败保持config不变。
inline int fit_preview_output(const display_size& area, const scl_output_capabilities& caps,
    const sensor_mode& source, scl_output_config& config)
{
    if (!area.width || !area.height || !caps.width_alignment || !caps.height_alignment) {
        return hal::CONTROL_INVALID_STATE;
    }
    // 按源的实际输出比例内接显示区域，不能只因屏幕方向变化交换缩放宽高。
    if (!source.width || !source.height) { return hal::CONTROL_INVALID_ARGUMENT; }
    const std::uint64_t aspect_width = source.width;
    const std::uint64_t aspect_height = source.height;
    std::uint64_t width = std::min(area.width, caps.max_width);
    std::uint64_t height = std::min(area.height, caps.max_height);
    if (width * aspect_height <= height * aspect_width) { height = width * aspect_height / aspect_width; }
    else { width = height * aspect_width / aspect_height; }
    // NV12 和 SCL 的要求均须满足，以 64 位计算避免对齐值相乘溢出。
    constexpr std::uint64_t kNv12Alignment = 2;
    const auto width_alignment = std::lcm(std::uint64_t(caps.width_alignment), kNv12Alignment);
    const auto height_alignment = std::lcm(std::uint64_t(caps.height_alignment), kNv12Alignment);
    width -= width % width_alignment;
    height -= height % height_alignment;
    if (!width || !height || width < caps.min_width || height < caps.min_height) {
        return hal::CONTROL_INVALID_ARGUMENT;
    }
    config = {true, {}, static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height)};
    return hal::CONTROL_OK;
}
}
#endif

#ifndef BSP_308G_SENSOR_MODES_H
#define BSP_308G_SENSOR_MODES_H

#include <cstdint>
#include <vector>

namespace bsp_308g {

// SDK 模式编号留在平台层；尺寸使用与 sv_vif 相同的有效裁切尺寸。
struct sensor_mode {
    std::uint32_t index;
    std::uint32_t width;
    std::uint32_t height;
    std::uint32_t fps;
};

// 只查询，不调用 SetRes/SetFps/Enable；失败保持调用方输出不变。
// 每个 SDK 档位提供最高帧率，以及范围内的 30fps（不重复）。
bool query_sensor_modes(std::uint32_t sensor_id, std::vector<sensor_mode>& modes);

}
#endif

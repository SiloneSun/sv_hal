#ifndef BSP_308G_SENSOR_MODES_H
#define BSP_308G_SENSOR_MODES_H

#include <cstdint>
#include <vector>
#include <memory>

namespace sv { class sv_vif; }

namespace bsp_308g {

// SDK 模式编号留在平台层；宽高使用 stOutputSize，stCropRect 仅描述 ROI。
struct sensor_mode {
    std::uint32_t index;
    std::uint32_t width;
    std::uint32_t height;
    std::uint32_t fps;
};

// 只查询，不调用 SetRes/SetFps/Enable；失败保持调用方输出不变。
// 每个 SDK 档位提供最高帧率，以及范围内的 30fps（不重复）。
bool query_sensor_modes(std::uint32_t sensor_id, std::vector<sensor_mode>& modes);

// 查询硬件当前模式和帧率，不使用 sv_sensor 的缓存；不修改硬件。
bool sensor_mode_matches(std::uint32_t sensor_id, const sensor_mode& expected);

// 已停止、无连接且输出未使能时原位换档；保留 VIF/group/Sensor 对象。
// 失败可能已关闭 Sensor 或部分改变硬件；不能靠同编号重调保证恢复，
// 调用方须执行可靠恢复（当前 adaptor 重建旧源兜底），禁止直接继续启动。
// 复用原 set_resolution/set_fps，并补上 VIF 初始化及硬件/元数据校验。
bool configure_stopped_vif(const std::shared_ptr<sv::sv_vif>& vif,
                           std::uint32_t sensor_id, const sensor_mode& expected);

}
#endif

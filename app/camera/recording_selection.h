#ifndef SX_APP_RECORDING_SELECTION_H
#define SX_APP_RECORDING_SELECTION_H

#include "recording_config.h"
#include "hal/hal_sensor.h"
#include "hal/hal_scl.h"

namespace sx_app {

enum class recording_direction { landscape, portrait };

// 无资源操作的请求格式校验，供公共源调整前使用；方向校验仍需实际屏幕状态。
std::int32_t validate_recording_request(const recording_request& request);

struct recording_selection_context {
    recording_direction direction = recording_direction::landscape;
    // 调用方提供当前或待采用模式的实际输出规格，不能使用 ROI。
    hal::sensor_mode sensor;
    hal::scl_output_capabilities scl_capabilities;
};

// 纯计算，不创建/修改节点、不切换模式、不读屏幕、不占用硬件。
// 严格保持 Sensor 输出比例，不自动裁切、交换宽高或上采样；帧率按有理数比较。
// 候选还须经具体 adaptor 的 set_config/绑定检查，并非硬件资源可用性保证。
// 成功替换输出，失败保持输出；无匹配项返回 UNSUPPORTED。
std::int32_t filter_recording_profiles(const recording_request& request,
    const recording_selection_context& context,
    const std::vector<hal::venc_profile>& candidates,
    std::vector<hal::venc_profile>& supported);

// 自动模式按像素数选择最大项，并列时保留列表首项；显式尺寸严格匹配。
// 方向冲突为 INVALID_ARGUMENT；列表外/能力不符为 UNSUPPORTED。
// 保留请求及最终配置两份信息，失败不改变输出；不静默改写显式尺寸/码率。
std::int32_t select_recording_config(const recording_request& request,
    const recording_selection_context& context,
    const std::vector<hal::venc_profile>& candidates,
    resolved_recording_config& result);

}
#endif

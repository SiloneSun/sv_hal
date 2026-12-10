#include "sensor_modes.h"
#include "sv_sys.h"
#include "mi_sensor.h"
#include <limits>
#include <utility>

namespace bsp_308g {

bool query_sensor_modes(std::uint32_t sensor_id, std::vector<sensor_mode>& modes)
{
    // 复用 sv_element 的系统环境，不通过 get_sensor 创建或启用 Sensor。
    const auto environment = sv::sv_sys::get_instance();
    if (!environment) { return false; }
    MI_U32 count = 0;
    const auto queried = MI_SNR_QueryResCount(sensor_id, &count);
    // GetCurRes 使用 MI_U8 模式编号，拒绝无法被该接口表示的表。
    if (queried != MI_SUCCESS || !count || count > 256) {
        LOGD("308G sensor: QueryResCount failed, status=%d, count=%u", queried, count);
        return false;
    }
    std::vector<sensor_mode> result;
    for (MI_U32 index = 0; index < count; ++index) {
        MI_SNR_Res_t info{};
        const auto status = MI_SNR_GetRes(sensor_id, index, &info);
        if (status != MI_SUCCESS) {
            LOGD("308G sensor: GetRes failed, index=%u, status=%d", index, status);
            return false;
        }
        if (!info.stCropRect.u16Width || !info.stCropRect.u16Height || !info.u32MaxFps ||
            info.u32MinFps > info.u32MaxFps ||
            info.u32MaxFps > static_cast<MI_U32>(std::numeric_limits<int>::max())) {
            LOGD("308G sensor: invalid mode metadata, index=%u", index);
            return false;
        }
        result.push_back({index, info.stCropRect.u16Width, info.stCropRect.u16Height,
                          info.u32MaxFps});
        if (info.u32MinFps <= 30 && info.u32MaxFps > 30) {
            result.push_back({index, info.stCropRect.u16Width, info.stCropRect.u16Height, 30});
        }
    }
    modes = std::move(result);
    return true;
}

}

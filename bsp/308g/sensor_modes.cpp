#include "utils/logging.h"
#include "sensor_modes.h"
#include "sv_sys.h"
#include "mi_sensor.h"
#include "mi_vif.h"
#include "sv_vif.h"
#include <limits>
#include <utility>

namespace bsp_308g {

bool configure_stopped_vif(const std::shared_ptr<sv::sv_vif>& vif,
                           std::uint32_t sensor_id, const sensor_mode& expected)
{
    if (!vif || !expected.fps || expected.fps > static_cast<unsigned>(std::numeric_limits<int>::max())) {
        return false;
    }
    const auto port = vif->get_outport(0);
    if (!port || port->is_connected() || port->get_enable()) { return false; }
    if (!vif->set_resolution(expected.index)) { return false; }
    // 原 set_resolution 忽略内部 init_vif 的结果。再次通过公开 init 核对，
    // 同模式恢复也重建 VIF device 属性，避免失败后仅按相同编号直接跳过。
    if (!vif->init() || !vif->set_fps(static_cast<int>(expected.fps)) ||
        !sensor_mode_matches(sensor_id, expected) ||
        vif->get_fps() != static_cast<int>(expected.fps)) { return false; }
    const auto& modes = vif->get_resolution_list();
    if (expected.index >= modes.size()) { return false; }
    const auto& resolution = modes[expected.index];
    // 原 sv_vif 的端口规格是 ROI，刷新到当前档位；HAL mode 使用 OutputSize。
    sv::sv_mediainfo media{};
    media.v.rc.w = resolution.stCropRect.u16Width;
    media.v.rc.h = resolution.stCropRect.u16Height;
    if (!media.v.rc.w || !media.v.rc.h || !port->set_mediainfo(media)) { return false; }
    port->set_fps(expected.fps);
    MI_VIF_DevStatus_t device{};
    if (MI_VIF_GetDevStatus(vif->get_devid(), &device) != MI_SUCCESS ||
        !device.bGroupCreated || !device.bDevEn || port->is_connected() || port->get_enable()) {
        return false;
    }
    return true;
}

bool sensor_mode_matches(std::uint32_t sensor_id, const sensor_mode& expected)
{
    MI_U8 index = 0;
    MI_SNR_Res_t resolution{};
    MI_U32 fps = 0;
    if (MI_SNR_GetCurRes(sensor_id, &index, &resolution) != MI_SUCCESS ||
        MI_SNR_GetFps(sensor_id, &fps) != MI_SUCCESS) { return false; }
    return index == expected.index && fps == expected.fps &&
        resolution.stOutputSize.u16Width == expected.width &&
        resolution.stOutputSize.u16Height == expected.height;
}

bool query_sensor_modes(std::uint32_t sensor_id, std::vector<sensor_mode>& modes)
{
    // 复用 sv_element 的系统环境，不通过 get_sensor 创建或启用 Sensor。
    const auto environment = sv::sv_sys::get_instance();
    if (!environment) { return false; }
    MI_U32 count = 0;
    const auto queried = MI_SNR_QueryResCount(sensor_id, &count);
    // GetCurRes 使用 MI_U8 模式编号，拒绝无法被该接口表示的表。
    if (queried != MI_SUCCESS || !count || count > 256) {
        SV_LOG_ERROR("bsp.sensor", "308G sensor: QueryResCount failed, status=%d, count=%u", queried, count);
        return false;
    }
    std::vector<sensor_mode> result;
    for (MI_U32 index = 0; index < count; ++index) {
        MI_SNR_Res_t info{};
        const auto status = MI_SNR_GetRes(sensor_id, index, &info);
        if (status != MI_SUCCESS) {
            SV_LOG_ERROR("bsp.sensor", "308G sensor: GetRes failed, index=%u, status=%d", index, status);
            return false;
        }
        if (!info.stOutputSize.u16Width || !info.stOutputSize.u16Height || !info.u32MaxFps ||
            info.u32MinFps > info.u32MaxFps ||
            info.u32MaxFps > static_cast<MI_U32>(std::numeric_limits<int>::max())) {
            SV_LOG_DEBUG("bsp.sensor", "308G sensor: invalid mode metadata, index=%u", index);
            return false;
        }
        result.push_back({index, info.stOutputSize.u16Width, info.stOutputSize.u16Height,
                          info.u32MaxFps});
        if (info.u32MinFps <= 30 && info.u32MaxFps > 30) {
            result.push_back({index, info.stOutputSize.u16Width, info.stOutputSize.u16Height, 30});
        }
    }
    modes = std::move(result);
    return true;
}

}

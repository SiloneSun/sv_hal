#ifndef BSP_308G_VENC_PROFILES_H
#define BSP_308G_VENC_PROFILES_H

#include <cstdint>
#include <vector>

namespace bsp_308g {

enum class profile_codec { h264, h265, mjpeg };
struct venc_profile {
    profile_codec codec;
    std::uint32_t width;
    std::uint32_t height;
    std::uint32_t fps;
    std::uint32_t bitrate_bps; // bit/s，已完成旧配置单位换算。
};

// 本地候选规格，只读，不依赖 HAL 或另一应用，不预留硬件资源。
const std::vector<venc_profile>& get_venc_profiles();

}
#endif

#ifndef HAL_MEDIA_INFO_H
#define HAL_MEDIA_INFO_H

#include <cstdint>

namespace hal {

// HAL 格式标识，不使用平台 SDK 的枚举值；按需求继续扩展。
enum class pixel_format : std::uint32_t {
    UNKNOWN = 0,
    I420 = 1,
    // Y 平面 + UV 交错平面的 YUV420；与 I420 的三平面布局不同。
    NV12 = 2
};

typedef struct media_info {
    std::uint32_t width=0;
    std::uint32_t height=0;
    pixel_format format=pixel_format::UNKNOWN;
    // 帧率为 fps_num / fps_den；0/0 表示尚未确定，已知帧率的分母不能为零。
    std::uint32_t fps_num=0;
    std::uint32_t fps_den=0;
} media_info_t;

}
#endif

#ifndef BSP_TEST_MEDIA_INFO_H
#define BSP_TEST_MEDIA_INFO_H

#include <cstdint>

namespace test_bsp {

// BSP 自身的数据描述，不依赖 HAL；由 adaptor 转换到 HAL 类型。
enum class pixel_format : std::uint32_t { UNKNOWN=0, I420=1 };
struct media_info {
    std::uint32_t width=0;
    std::uint32_t height=0;
    pixel_format format=pixel_format::UNKNOWN;
    std::uint32_t fps_num=0;
    std::uint32_t fps_den=0;
};

}
#endif

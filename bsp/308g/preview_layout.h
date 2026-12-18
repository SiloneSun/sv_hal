#ifndef BSP_308G_PREVIEW_LAYOUT_H
#define BSP_308G_PREVIEW_LAYOUT_H
#include <cstdint>
namespace bsp_308g {
// 在逻辑屏幕内等比内接，再逆向补偿物理面板方向；不改变源图比例或镜像。
struct preview_layout {
    std::uint32_t source_width = 0, source_height = 0;
    std::uint32_t logical_width = 0, logical_height = 0;
    std::uint32_t width = 0, height = 0, left = 0, top = 0;
    unsigned rotation = 0;
};
bool fit_preview(std::uint32_t source_width, std::uint32_t source_height,
                 std::uint32_t panel_width, std::uint32_t panel_height,
                 unsigned rotation, preview_layout& layout);
bool preview_source_pixel(const preview_layout& layout, std::uint32_t x, std::uint32_t y,
                          std::uint32_t& source_x, std::uint32_t& source_y);
}
#endif

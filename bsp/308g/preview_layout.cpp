#include "preview_layout.h"
namespace bsp_308g {
bool fit_preview(std::uint32_t sw, std::uint32_t sh, std::uint32_t pw, std::uint32_t ph,
                 unsigned rotation, preview_layout& output)
{
    if (!sw || !sh || !pw || !ph || (rotation != 0 && rotation != 90 && rotation != 180 && rotation != 270)) { return false; }
    const bool sideways = rotation == 90 || rotation == 270;
    const auto available_width = sideways ? ph : pw;
    const auto available_height = sideways ? pw : ph;
    std::uint32_t width = available_width, height = available_height;
    if (std::uint64_t(width) * sh <= std::uint64_t(height) * sw) {
        height = static_cast<std::uint32_t>(std::uint64_t(width) * sh / sw);
    } else { width = static_cast<std::uint32_t>(std::uint64_t(height) * sw / sh); }
    if (!width || !height) { return false; }
    preview_layout result;
    result.source_width = sw; result.source_height = sh;
    result.logical_width = width; result.logical_height = height;
    result.width = sideways ? height : width;
    result.height = sideways ? width : height;
    result.left = (pw - result.width) / 2;
    result.top = (ph - result.height) / 2;
    result.rotation = rotation;
    output = result;
    return true;
}
bool preview_source_pixel(const preview_layout& layout, std::uint32_t x, std::uint32_t y,
                          std::uint32_t& sx, std::uint32_t& sy)
{
    if (x >= layout.width || y >= layout.height || !layout.logical_width || !layout.logical_height ||
        !layout.source_width || !layout.source_height) { return false; }
    std::uint32_t lx = x, ly = y;
    switch (layout.rotation) {
    case 0: break;
    case 90: lx = layout.logical_width - 1 - y; ly = x; break;
    case 180: lx = layout.logical_width - 1 - x; ly = layout.logical_height - 1 - y; break;
    case 270: lx = y; ly = layout.logical_height - 1 - x; break;
    default: return false;
    }
    sx = static_cast<std::uint32_t>(std::uint64_t(lx) * layout.source_width / layout.logical_width);
    sy = static_cast<std::uint32_t>(std::uint64_t(ly) * layout.source_height / layout.logical_height);
    return sx < layout.source_width && sy < layout.source_height;
}
}

#include "bsp/308g/preview_layout.h"
#include <cstdlib>
#include <cstdint>
#include <initializer_list>
namespace {
void check(bool value) { if (!value) { std::abort(); } return; }
void check_corners(unsigned rotation, unsigned a, unsigned b, unsigned c, unsigned d)
{
    bsp_308g::preview_layout layout;
    check(bsp_308g::fit_preview(4, 2, 4, 4, rotation, layout));
    const unsigned xs[] = {0, layout.width - 1, 0, layout.width - 1};
    const unsigned ys[] = {0, 0, layout.height - 1, layout.height - 1};
    const unsigned expected[] = {a,b,c,d};
    for (unsigned i = 0; i < 4; ++i) {
        std::uint32_t x, y;
        check(bsp_308g::preview_source_pixel(layout, xs[i], ys[i], x, y));
        check(y * 4 + x == expected[i]);
    }
    return;
}
}
int main()
{
    bsp_308g::preview_layout portrait, landscape;
    check(bsp_308g::fit_preview(170, 94, 170, 320, 0, portrait));
    check(portrait.width == 170 && portrait.height == 94 && portrait.top == 113);
    check(bsp_308g::fit_preview(170, 94, 170, 320, 90, landscape));
    check(landscape.height > 300 && landscape.width == 170 && landscape.top < 10);
    check(bsp_308g::fit_preview(170, 302, 170, 320, 90, landscape));
    check(landscape.width == 170 && landscape.height < 100 && landscape.top > 100);
    check_corners(0, 0, 3, 4, 7);
    check_corners(90, 3, 7, 0, 4);
    check_corners(180, 7, 4, 3, 0);
    check_corners(270, 4, 0, 7, 3);
    for (const auto angle : {0u,90u,180u,270u}) {
        bsp_308g::preview_layout layout;
        check(bsp_308g::fit_preview(302, 170, 170, 320, angle, layout));
        check(layout.left + layout.width <= 170 && layout.top + layout.height <= 320);
        for (unsigned y = 0; y < layout.height; ++y) {
            for (unsigned x = 0; x < layout.width; ++x) {
                std::uint32_t sx, sy;
                check(bsp_308g::preview_source_pixel(layout, x, y, sx, sy) && sx < 302 && sy < 170);
            }
        }
    }
    const auto old = landscape;
    check(!bsp_308g::fit_preview(0, 94, 170, 320, 90, landscape));
    check(landscape.width == old.width && landscape.rotation == old.rotation);
    check(!bsp_308g::fit_preview(170, 94, 170, 320, 45, landscape));
    return 0;
}

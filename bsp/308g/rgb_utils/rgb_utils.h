// SX_MP_PORT_BEGIN: from base 5ba0a67b36d99b645a0ca6bd81b959b878e6593e, author yzw <yzw@seevision.cn>, local snapshot of sv_stream_demo/camera/fb/rgb_utils/rgb_utils.h
#ifndef __SV_RGB_UTILS_H__
#define __SV_RGB_UTILS_H__
#include <memory>
#include "sv_common_def.h"

enum ENUM_COLOR{
    E_BLACK = 0,
    E_WHITE,
    E_RED,
    E_GREEN,
    E_BLUE,
    E_GRADIENT,
};


void rotate_and_map_rgb565(const void* display_data, void* m_framebuffer, int src_w, int src_h, int dst_w, int dst_h);
void rotate_and_map_bgr666_24b(const void* display_data, void* m_framebuffer, int src_w, int src_h, int dst_w, int dst_h);

int colorFormatConvert(const char *src, int src_width, int src_height, int src_stride, sv::sv_subtype src_format,
                        std::vector<uint8_t>& dst_,  sv::sv_subtype dst_format);
void ScreenColor(char *dst, int width, int height, ENUM_COLOR color, sv::sv_subtype type = sv::subtype_rgb565);
void ScreenColorRGB565(char *dst, int width, int height, ENUM_COLOR color);
void ScreenColorRGB666_24b(char *dst, int width, int height, ENUM_COLOR color);
void ScreenColorBGR666_24b(char *dst, int width, int height, ENUM_COLOR color);
void copy_rgb565_centered(const void* display_data, void* m_framebuffer, int src_w, int src_h, int dst_w, int dst_h);
void copy_rgb888_centered(const void* display_data, void* m_framebuffer, int src_w, int src_h, int dst_w, int dst_h);
#endif
// SX_MP_PORT_END: from base 5ba0a67b36d99b645a0ca6bd81b959b878e6593e

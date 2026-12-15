// SX_MP_PORT_BEGIN: from base eef778c67c54cecae1de8d5c0fc7985b9cfd250f, author sunxilong <sunxilong@seevision.cn>, local snapshot of sv_stream_demo/camera/fb/rgb_utils/rgb_utils.cpp
#include "utils/logging.h"
#include "rgb_utils.h"
#include <string.h>
#include <cstdlib>
#include "sv_element_dbg.h"
#include <sys/mman.h>
#include <stdint.h>


// Floyd-Steinberg 抖动系数（固定点整数版，避免浮点）
#define FS_R 7
#define FS_G 3
#define FS_B 5
#define FS_D 16

int colorFormatConvert(const char *src, int src_width, int src_height, int src_stride, sv::sv_subtype src_format, std::vector<uint8_t> &dst_, sv::sv_subtype dst_format)
{
    if(src_format == sv::subtype_argb8888 && dst_format == sv::subtype_rgb565)
    {
        dst_.resize(src_width * src_height * 2);
        const uint32_t* src_pixels = reinterpret_cast<const uint32_t*>(src);
        uint16_t* dst_pixels = reinterpret_cast<uint16_t*>(dst_.data());

        // 创建临时缓冲区存储误差（只保留当前行和下一行）
        int16_t *error_r = static_cast<int16_t*>(calloc(src_width + 2, sizeof(int16_t))); // 多留2个边界
        int16_t *error_g = static_cast<int16_t*>(calloc(src_width + 2, sizeof(int16_t)));
        int16_t *error_b = static_cast<int16_t*>(calloc(src_width + 2, sizeof(int16_t)));

        for (int y = 0; y < src_height; y++) {
            for (int x = 0; x < src_width; x++) {
                int i = y * src_width + x;
                uint32_t argb = src_pixels[y * (src_stride / 4) + x];
                int r = ((argb >> 16) & 0xFF) + error_r[x + 1];
                int g = ((argb >> 8)  & 0xFF) + error_g[x + 1];
                int b = (argb & 0xFF)           + error_b[x + 1];

                // 钳位到 0~255
                if (r < 0) r = 0; else if (r > 255) r = 255;
                if (g < 0) g = 0; else if (g > 255) g = 255;
                if (b < 0) b = 0; else if (b > 255) b = 255;

                // 量化到 RGB565
                int qr = r >> 3;
                int qg = g >> 2;
                int qb = b >> 3;

                // 计算量化误差
                int err_r = r - (qr << 3);
                int err_g = g - (qg << 2);
                int err_b = b - (qb << 3);

                // 写入目标
                dst_pixels[i] = (qr << 11) | (qg << 5) | qb;

                // 扩散误差到右边和下边邻居（注意边界检查）
                if (x + 1 < src_width) {
                    error_r[x + 2] += err_r * FS_R / FS_D;
                    error_g[x + 2] += err_g * FS_R / FS_D;
                    error_b[x + 2] += err_b * FS_R / FS_D;
                }
                if (y + 1 < src_height) {
                    if (x > 0) {
                        error_r[x]     += err_r * FS_G / FS_D;
                        error_g[x]     += err_g * FS_G / FS_D;
                        error_b[x]     += err_b * FS_G / FS_D;
                    }
                    error_r[x + 1]     += err_r * FS_B / FS_D;
                    error_g[x + 1]     += err_g * FS_B / FS_D;
                    error_b[x + 1]     += err_b * FS_B / FS_D;
                    if (x + 1 < src_width) {
                        error_r[x + 2] += err_r * FS_D / FS_D; // 实际是 1/16，这里简化
                        error_g[x + 2] += err_g * FS_D / FS_D;
                        error_b[x + 2] += err_b * FS_D / FS_D;
                    }
                }
            }
            // 清空当前行误差（准备下一行）
            memset(error_r, 0, (src_width + 2) * sizeof(int16_t));
            memset(error_g, 0, (src_width + 2) * sizeof(int16_t));
            memset(error_b, 0, (src_width + 2) * sizeof(int16_t));
        }

        free(error_r);
        free(error_g);
        free(error_b);
        return 0;
    }
    else if(src_format == sv::subtype_argb8888 && dst_format == sv::subtype_rgb666_24b)
    {
        dst_.resize(src_width * src_height * 3); // RGB666 每像素3字节
        const uint32_t* src_pixels = reinterpret_cast<const uint32_t*>(src);
        uint8_t* dst_pixels = dst_.data();

        // 创建临时缓冲区存储误差（只保留当前行和下一行）
        int16_t *error_r = static_cast<int16_t*>(calloc(src_width + 2, sizeof(int16_t))); // 多留2个边界
        int16_t *error_g = static_cast<int16_t*>(calloc(src_width + 2, sizeof(int16_t)));
        int16_t *error_b = static_cast<int16_t*>(calloc(src_width + 2, sizeof(int16_t)));

        for (int y = 0; y < src_height; y++) {
            for (int x = 0; x < src_width; x++) {
                int i = y * src_width + x;
                uint32_t argb = src_pixels[y * (src_stride / 4) + x];
                int r = ((argb >> 16) & 0xFF) + error_r[x + 1];
                int g = ((argb >> 8)  & 0xFF) + error_g[x + 1];
                int b = (argb & 0xFF)           + error_b[x + 1];

                // 钳位到 0~255
                if (r < 0) r = 0; else if (r > 255) r = 255;
                if (g < 0) g = 0; else if (g > 255) g = 255;
                if (b < 0) b = 0; else if (b > 255) b = 255;

                // 量化到 RGB666
                int qr = r >> 2; // 8位到6位
                int qg = g >> 2;
                int qb = b >> 2;

                // 计算量化误差
                int err_r = r - (qr << 2);
                int err_g = g - (qg << 2);
                int err_b = b - (qb << 2);

                // 写入目标 (RGB666 格式: 每个颜色占用8bit，前6bit有效，后2bit冗余)
                dst_pixels[i * 3 + 0] = (qr & 0x3F) << 2; // R 6位，左移2位填充到8位
                dst_pixels[i * 3 + 1] = (qg & 0x3F) << 2; // G 6位，左移2位填充到8位
                dst_pixels[i * 3 + 2] = (qb & 0x3F) << 2; // B 6位，左移2位填充到8位

                // 扩散误差到右边和下边邻居（注意边界检查）
                if (x + 1 < src_width) {
                    error_r[x + 2] += err_r * FS_R / FS_D;
                    error_g[x + 2] += err_g * FS_R / FS_D;
                    error_b[x + 2] += err_b * FS_R / FS_D;
                }
                if (y + 1 < src_height) {
                    if (x > 0) {
                        error_r[x]     += err_r * FS_G / FS_D;
                        error_g[x]     += err_g * FS_G / FS_D;
                        error_b[x]     += err_b * FS_G / FS_D;
                    }
                    error_r[x + 1]     += err_r * FS_B / FS_D;
                    error_g[x + 1]     += err_g * FS_B / FS_D;
                    error_b[x + 1]     += err_b * FS_B / FS_D;
                    if (x + 1 < src_width) {
                        error_r[x + 2] += err_r * FS_D / FS_D; // 实际是 1/16，这里简化
                        error_g[x + 2] += err_g * FS_D / FS_D;
                        error_b[x + 2] += err_b * FS_D / FS_D;
                    }
                }
            }
            // 清空当前行误差（准备下一行）
            memset(error_r, 0, (src_width + 2) * sizeof(int16_t));
            memset(error_g, 0, (src_width + 2) * sizeof(int16_t));
            memset(error_b, 0, (src_width + 2) * sizeof(int16_t));
        }

        free(error_r);
        free(error_g);
        free(error_b);
        return 0;
    }
    else if (src_format == sv::subtype_argb8888 && dst_format == sv::subtype_bgr666_24b)
    {
        dst_.resize(src_width * src_height * 3);
        const uint32_t* src_pixels = reinterpret_cast<const uint32_t*>(src);
        uint8_t* dst_pixels = dst_.data();

        int16_t *error_r = static_cast<int16_t*>(calloc(src_width + 2, sizeof(int16_t)));
        int16_t *error_g = static_cast<int16_t*>(calloc(src_width + 2, sizeof(int16_t)));
        int16_t *error_b = static_cast<int16_t*>(calloc(src_width + 2, sizeof(int16_t)));

        if (!error_r || !error_g || !error_b) {
            free(error_r); free(error_g); free(error_b);
            return -1;
        }

        for (int y = 0; y < src_height; y++) {
            int16_t cur_err_r = 0;
            int16_t cur_err_g = 0;
            int16_t cur_err_b = 0;

            for (int x = 0; x < src_width; x++) {
                int i = y * src_width + x;
                uint32_t argb = src_pixels[y * (src_stride / 4) + x];

                int r_orig = ((argb >> 16) & 0xFF);
                int g_orig = ((argb >> 8)  & 0xFF);
                int b_orig = (argb & 0xFF);

                int16_t prev_err_r = error_r[x + 1];
                int16_t prev_err_g = error_g[x + 1];
                int16_t prev_err_b = error_b[x + 1];

                error_r[x + 1] = 0;
                error_g[x + 1] = 0;
                error_b[x + 1] = 0;

                int r = r_orig + prev_err_r + cur_err_r;
                int g = g_orig + prev_err_g + cur_err_g;
                int b = b_orig + prev_err_b + cur_err_b;

                if (r < 0) r = 0; else if (r > 255) r = 255;
                if (g < 0) g = 0; else if (g > 255) g = 255;
                if (b < 0) b = 0; else if (b > 255) b = 255;

                int qr = r >> 2;
                int qg = g >> 2;
                int qb = b >> 2;

                int err_r = r - (qr << 2);
                int err_g = g - (qg << 2);
                int err_b = b - (qb << 2);

                dst_pixels[i * 3 + 0] = (qb & 0x3F) << 2;
                dst_pixels[i * 3 + 1] = (qg & 0x3F) << 2;
                dst_pixels[i * 3 + 2] = (qr & 0x3F) << 2;

                cur_err_r = (err_r * 7) / 16;
                cur_err_g = (err_g * 7) / 16;
                cur_err_b = (err_b * 7) / 16;

                if (x > 0) {
                    error_r[x]     += (err_r * 3) / 16;
                    error_g[x]     += (err_g * 3) / 16;
                    error_b[x]     += (err_b * 3) / 16;
                }

                error_r[x + 1]     += (err_r * 5) / 16;
                error_g[x + 1]     += (err_g * 5) / 16;
                error_b[x + 1]     += (err_b * 5) / 16;

                if (x + 1 < src_width) {
                    error_r[x + 2] += (err_r * 1) / 16;
                    error_g[x + 2] += (err_g * 1) / 16;
                    error_b[x + 2] += (err_b * 1) / 16;
                }
            }
        }

        free(error_r);
        free(error_g);
        free(error_b);
        return 0;
    }else if(src_format == sv::subtype_yuv420 && dst_format == sv::subtype_rgb565)
    {
        dst_.resize(src_width * src_height * 2);
        const uint8_t* y_plane = reinterpret_cast<const uint8_t*>(src);
        const uint8_t* uv_plane = y_plane + src_width * src_height;

        uint16_t* dst_pixels = reinterpret_cast<uint16_t*>(dst_.data());

        // 创建临时缓冲区存储误差（只保留当前行和下一行）
        int16_t *error_r = static_cast<int16_t*>(calloc(src_width + 2, sizeof(int16_t)));
        int16_t *error_g = static_cast<int16_t*>(calloc(src_width + 2, sizeof(int16_t)));
        int16_t *error_b = static_cast<int16_t*>(calloc(src_width + 2, sizeof(int16_t)));

        if (!error_r || !error_g || !error_b) {
            free(error_r); free(error_g); free(error_b);
            return -1;
        }

        for (int y = 0; y < src_height; y++) {
            int16_t cur_err_r = 0;
            int16_t cur_err_g = 0;
            int16_t cur_err_b = 0;

            for (int x = 0; x < src_width; x++) {
                int i = y * src_width + x;

                // 读取NV12数据（YUV420的NV12格式）
                int y_val = y_plane[y * src_width + x];

                // 计算UV采样位置（NV12格式：UV交错存储）
                int u_x = x / 2;
                int u_y = y / 2;
                int uv_idx = u_y * (src_width / 2) + u_x;

                int u_val = uv_plane[uv_idx * 2];     // U分量
                int v_val = uv_plane[uv_idx * 2 + 1]; // V分量

                // YUV转RGB（BT.601标准）
                int c = y_val - 16;
                int d = u_val - 128;
                int e = v_val - 128;

                int r = (298 * c + 409 * e + 128) >> 8;
                int g = (298 * c - 100 * d - 208 * e + 128) >> 8;
                int b = (298 * c + 516 * d + 128) >> 8;

                // 钳位到0~255
                if (r < 0) r = 0; else if (r > 255) r = 255;
                if (g < 0) g = 0; else if (g > 255) g = 255;
                if (b < 0) b = 0; else if (b > 255) b = 255;

                // 误差扩散
                int16_t prev_err_r = error_r[x + 1];
                int16_t prev_err_g = error_g[x + 1];
                int16_t prev_err_b = error_b[x + 1];

                error_r[x + 1] = 0;
                error_g[x + 1] = 0;
                error_b[x + 1] = 0;

                r += prev_err_r + cur_err_r;
                g += prev_err_g + cur_err_g;
                b += prev_err_b + cur_err_b;

                if (r < 0) r = 0; else if (r > 255) r = 255;
                if (g < 0) g = 0; else if (g > 255) g = 255;
                if (b < 0) b = 0; else if (b > 255) b = 255;

                // 量化到RGB565
                int qr = r >> 3;
                int qg = g >> 2;
                int qb = b >> 3;

                int err_r = r - (qr << 3);
                int err_g = g - (qg << 2);
                int err_b = b - (qb << 3);

                // 写入RGB565
                dst_pixels[i] = (qr << 11) | (qg << 5) | qb;

                // 扩散误差（Floyd-Steinberg）
                cur_err_r = (err_r * 7) / 16;
                cur_err_g = (err_g * 7) / 16;
                cur_err_b = (err_b * 7) / 16;

                if (x > 0) {
                    error_r[x]     += (err_r * 3) / 16;
                    error_g[x]     += (err_g * 3) / 16;
                    error_b[x]     += (err_b * 3) / 16;
                }

                error_r[x + 1]     += (err_r * 5) / 16;
                error_g[x + 1]     += (err_g * 5) / 16;
                error_b[x + 1]     += (err_b * 5) / 16;

                if (x + 1 < src_width) {
                    error_r[x + 2] += (err_r * 1) / 16;
                    error_g[x + 2] += (err_g * 1) / 16;
                    error_b[x + 2] += (err_b * 1) / 16;
                }
            }
        }

        free(error_r);
        free(error_g);
        free(error_b);
        return 0;
    }
    else if(src_format == sv::subtype_yuv420 && dst_format == sv::subtype_bgr666_24b)
    {
        dst_.resize(src_width * src_height * 3);
        const uint8_t* y_plane = reinterpret_cast<const uint8_t*>(src);
        const uint8_t* uv_plane = y_plane + src_width * src_height;

        uint8_t* dst_pixels = dst_.data();

        // 创建临时缓冲区存储误差（只保留当前行和下一行）
        int16_t *error_r = static_cast<int16_t*>(calloc(src_width + 2, sizeof(int16_t)));
        int16_t *error_g = static_cast<int16_t*>(calloc(src_width + 2, sizeof(int16_t)));
        int16_t *error_b = static_cast<int16_t*>(calloc(src_width + 2, sizeof(int16_t)));

        if (!error_r || !error_g || !error_b) {
            free(error_r); free(error_g); free(error_b);
            return -1;
        }

        for (int y = 0; y < src_height; y++) {
            int16_t cur_err_r = 0;
            int16_t cur_err_g = 0;
            int16_t cur_err_b = 0;

            for (int x = 0; x < src_width; x++) {
                int i = y * src_width + x;

                // 读取NV12数据（YUV420的NV12格式）
                int y_val = y_plane[y * src_width + x];

                // 计算UV采样位置（NV12格式：UV交错存储）
                int u_x = x / 2;
                int u_y = y / 2;
                int uv_idx = u_y * (src_width / 2) + u_x;

                int u_val = uv_plane[uv_idx * 2];     // U分量
                int v_val = uv_plane[uv_idx * 2 + 1]; // V分量

                // YUV转RGB（BT.601标准）
                int c = y_val - 16;
                int d = u_val - 128;
                int e = v_val - 128;

                int r = (298 * c + 409 * e + 128) >> 8;
                int g = (298 * c - 100 * d - 208 * e + 128) >> 8;
                int b = (298 * c + 516 * d + 128) >> 8;

                // 钳位到0~255
                if (r < 0) r = 0; else if (r > 255) r = 255;
                if (g < 0) g = 0; else if (g > 255) g = 255;
                if (b < 0) b = 0; else if (b > 255) b = 255;

                // 误差扩散
                int16_t prev_err_r = error_r[x + 1];
                int16_t prev_err_g = error_g[x + 1];
                int16_t prev_err_b = error_b[x + 1];

                error_r[x + 1] = 0;
                error_g[x + 1] = 0;
                error_b[x + 1] = 0;

                r += prev_err_r + cur_err_r;
                g += prev_err_g + cur_err_g;
                b += prev_err_b + cur_err_b;

                if (r < 0) r = 0; else if (r > 255) r = 255;
                if (g < 0) g = 0; else if (g > 255) g = 255;
                if (b < 0) b = 0; else if (b > 255) b = 255;

                // 量化到RGB666（6位）
                int qr = r >> 2;
                int qg = g >> 2;
                int qb = b >> 2;

                int err_r = r - (qr << 2);
                int err_g = g - (qg << 2);
                int err_b = b - (qb << 2);

                // 写入BGR666_24b格式（BGR顺序，每分量6位左移2位填充到8位）
                dst_pixels[i * 3 + 0] = (qb & 0x3F) << 2;  // B分量
                dst_pixels[i * 3 + 1] = (qg & 0x3F) << 2;  // G分量
                dst_pixels[i * 3 + 2] = (qr & 0x3F) << 2;  // R分量

                // 扩散误差（Floyd-Steinberg）
                cur_err_r = (err_r * 7) / 16;
                cur_err_g = (err_g * 7) / 16;
                cur_err_b = (err_b * 7) / 16;

                if (x > 0) {
                    error_r[x]     += (err_r * 3) / 16;
                    error_g[x]     += (err_g * 3) / 16;
                    error_b[x]     += (err_b * 3) / 16;
                }

                error_r[x + 1]     += (err_r * 5) / 16;
                error_g[x + 1]     += (err_g * 5) / 16;
                error_b[x + 1]     += (err_b * 5) / 16;

                if (x + 1 < src_width) {
                    error_r[x + 2] += (err_r * 1) / 16;
                    error_g[x + 2] += (err_g * 1) / 16;
                    error_b[x + 2] += (err_b * 1) / 16;
                }
            }
        }

        free(error_r);
        free(error_g);
        free(error_b);
        return 0;
    }

    // 其他格式转换可以在这里添加
    return -1;
}


void ScreenColor(char *dst, int width, int height, ENUM_COLOR color, sv::sv_subtype type)
{
    if(dst == nullptr || dst == MAP_FAILED)
    {
        return;
    }

    switch (type) {
        case sv::subtype_rgb565:
            ScreenColorRGB565(dst, width, height, color);
            break;
        case sv::subtype_rgb666_24b:
            ScreenColorRGB666_24b(dst, width, height, color);
            break;
        case sv::subtype_bgr666_24b:
            ScreenColorBGR666_24b(dst, width, height, color);
            break;
        default:
            // 默认使用RGB565
            ScreenColorRGB565(dst, width, height, color);
            break;
    }
    return;
}

void ScreenColorRGB565(char *dst, int width, int height, ENUM_COLOR color)
{
    uint16_t* dst16 = reinterpret_cast<uint16_t*>(dst);
    int total_pixels = width * height;

    switch (color)
    {
    case E_BLACK:
        {
            uint16_t color_value = 0x0000;
            for (int i = 0; i < total_pixels; i++) {
                dst16[i] = color_value;
            }
        }
        break;
    case E_WHITE:
        {
            uint16_t color_value = 0xFFFF;
            for (int i = 0; i < total_pixels; i++) {
                dst16[i] = color_value;
            }
        }
        break;
    case E_RED:
        {
            uint16_t color_value = 0xF800;
            for (int i = 0; i < total_pixels; i++) {
                dst16[i] = color_value;
            }
        }
        break;
    case E_GREEN:
        {
            uint16_t color_value = 0x07E0;
            for (int i = 0; i < total_pixels; i++) {
                dst16[i] = color_value;
            }
        }
        break;
    case E_BLUE:
        {
            uint16_t color_value = 0x001F;
            for (int i = 0; i < total_pixels; i++) {
                dst16[i] = color_value;
            }
        }
        break;
    case E_GRADIENT:
        {
            // 将画面从左到右分成10个区域，渐变从黑到白
            int region_width = width / 10;
            for (int y = 0; y < height; y++) {
                for (int x = 0; x < width; x++) {
                    int region = x / region_width;
                    if (region > 9) region = 9;

                    // 计算该区域的灰度值 (0-255)
                    uint8_t gray = (region * 255) / 9;

                    // 转换为RGB565格式
                    uint16_t r5 = (gray >> 3) & 0x1F;
                    uint16_t g6 = (gray >> 2) & 0x3F;
                    uint16_t b5 = (gray >> 3) & 0x1F;
                    uint16_t color_value = (r5 << 11) | (g6 << 5) | b5;

                    int pixel_index = y * width + x;
                    dst16[pixel_index] = color_value;
                }
            }
        }
        break;
    default:
        {
            uint16_t color_value = 0x0000;
            for (int i = 0; i < total_pixels; i++) {
                dst16[i] = color_value;
            }
        }
        break;
    }
    return;
}

void ScreenColorRGB666_24b(char *dst, int width, int height, ENUM_COLOR color)
{
    uint8_t* dst8 = reinterpret_cast<uint8_t*>(dst);
    int total_pixels = width * height;

    switch (color)
    {
    case E_BLACK:
        {
            uint8_t r6 = 0, g6 = 0, b6 = 0;
            for (int i = 0; i < total_pixels; i++) {
                dst8[i * 3 + 0] = r6 << 2;  // R分量，左移2位填充到8位
                dst8[i * 3 + 1] = g6 << 2;  // G分量，左移2位填充到8位
                dst8[i * 3 + 2] = b6 << 2;  // B分量，左移2位填充到8位
            }
        }
        break;
    case E_WHITE:
        {
            uint8_t r6 = 63, g6 = 63, b6 = 63; // 6位最大值
            for (int i = 0; i < total_pixels; i++) {
                dst8[i * 3 + 0] = r6 << 2;  // R分量，左移2位填充到8位
                dst8[i * 3 + 1] = g6 << 2;  // G分量，左移2位填充到8位
                dst8[i * 3 + 2] = b6 << 2;  // B分量，左移2位填充到8位
            }
        }
        break;
    case E_RED:
        {
            uint8_t r6 = 63, g6 = 0, b6 = 0; // 红色：R最大，G和B为0
            for (int i = 0; i < total_pixels; i++) {
                dst8[i * 3 + 0] = r6 << 2;  // R分量，左移2位填充到8位
                dst8[i * 3 + 1] = g6 << 2;  // G分量，左移2位填充到8位
                dst8[i * 3 + 2] = b6 << 2;  // B分量，左移2位填充到8位
            }
        }
        break;
    case E_GREEN:
        {
            uint8_t r6 = 0, g6 = 63, b6 = 0; // 绿色：G最大，R和B为0
            for (int i = 0; i < total_pixels; i++) {
                dst8[i * 3 + 0] = r6 << 2;  // R分量，左移2位填充到8位
                dst8[i * 3 + 1] = g6 << 2;  // G分量，左移2位填充到8位
                dst8[i * 3 + 2] = b6 << 2;  // B分量，左移2位填充到8位
            }
        }
        break;
    case E_BLUE:
        {
            uint8_t r6 = 0, g6 = 0, b6 = 63; // 蓝色：B最大，R和G为0
            for (int i = 0; i < total_pixels; i++) {
                dst8[i * 3 + 0] = r6 << 2;  // R分量，左移2位填充到8位
                dst8[i * 3 + 1] = g6 << 2;  // G分量，左移2位填充到8位
                dst8[i * 3 + 2] = b6 << 2;  // B分量，左移2位填充到8位
            }
        }
        break;
    case E_GRADIENT:
        {
            // 将画面从左到右分成10个区域，渐变从黑到白
            int region_width = width / 10;
            for (int y = 0; y < height; y++) {
                for (int x = 0; x < width; x++) {
                    int region = x / region_width;
                    if (region > 9) region = 9;

                    // 计算该区域的灰度值 (0-255)
                    uint8_t gray = (region * 255) / 9;

                    // 转换为RGB666格式（6位）
                    uint8_t gray6 = (gray >> 2) & 0x3F;

                    int pixel_index = y * width + x;
                    dst8[pixel_index * 3 + 0] = gray6 << 2;  // R分量，左移2位填充到8位
                    dst8[pixel_index * 3 + 1] = gray6 << 2;  // G分量，左移2位填充到8位
                    dst8[pixel_index * 3 + 2] = gray6 << 2;  // B分量，左移2位填充到8位
                }
            }
        }
        break;
    default:
        {
            uint8_t r6 = 0, g6 = 0, b6 = 0;
            for (int i = 0; i < total_pixels; i++) {
                dst8[i * 3 + 0] = r6 << 2;  // R分量，左移2位填充到8位
                dst8[i * 3 + 1] = g6 << 2;  // G分量，左移2位填充到8位
                dst8[i * 3 + 2] = b6 << 2;  // B分量，左移2位填充到8位
            }
        }
        break;
    }
    return;
}

void ScreenColorBGR666_24b(char *dst, int width, int height, ENUM_COLOR color)
{
    uint8_t* dst8 = reinterpret_cast<uint8_t*>(dst);
    int total_pixels = width * height;

    switch (color)
    {
    case E_BLACK:
        {
            uint8_t r6 = 0, g6 = 0, b6 = 0;
            for (int i = 0; i < total_pixels; i++) {
                dst8[i * 3 + 0] = b6 << 2;  // B分量，左移2位填充到8位
                dst8[i * 3 + 1] = g6 << 2;  // G分量，左移2位填充到8位
                dst8[i * 3 + 2] = r6 << 2;  // R分量，左移2位填充到8位
            }
        }
        break;
    case E_WHITE:
        {
            uint8_t r6 = 63, g6 = 63, b6 = 63; // 6位最大值
            for (int i = 0; i < total_pixels; i++) {
                dst8[i * 3 + 0] = b6 << 2;  // B分量，左移2位填充到8位
                dst8[i * 3 + 1] = g6 << 2;  // G分量，左移2位填充到8位
                dst8[i * 3 + 2] = r6 << 2;  // R分量，左移2位填充到8位
            }
        }
        break;
    case E_RED:
        {
            uint8_t r6 = 63, g6 = 0, b6 = 0; // 红色：R最大，G和B为0
            for (int i = 0; i < total_pixels; i++) {
                dst8[i * 3 + 0] = b6 << 2;  // B分量，左移2位填充到8位
                dst8[i * 3 + 1] = g6 << 2;  // G分量，左移2位填充到8位
                dst8[i * 3 + 2] = r6 << 2;  // R分量，左移2位填充到8位
            }
        }
        break;
    case E_GREEN:
        {
            uint8_t r6 = 0, g6 = 63, b6 = 0; // 绿色：G最大，R和B为0
            for (int i = 0; i < total_pixels; i++) {
                dst8[i * 3 + 0] = b6 << 2;  // B分量，左移2位填充到8位
                dst8[i * 3 + 1] = g6 << 2;  // G分量，左移2位填充到8位
                dst8[i * 3 + 2] = r6 << 2;  // R分量，左移2位填充到8位
            }
        }
        break;
    case E_BLUE:
        {
            uint8_t r6 = 0, g6 = 0, b6 = 63; // 蓝色：B最大，R和G为0
            for (int i = 0; i < total_pixels; i++) {
                dst8[i * 3 + 0] = b6 << 2;  // B分量，左移2位填充到8位
                dst8[i * 3 + 1] = g6 << 2;  // G分量，左移2位填充到8位
                dst8[i * 3 + 2] = r6 << 2;  // R分量，左移2位填充到8位
            }
        }
        break;
    case E_GRADIENT:
        {
            // 将画面从左到右分成10个区域，渐变从黑到白
            int region_width = width / 10;
            for (int y = 0; y < height; y++) {
                for (int x = 0; x < width; x++) {
                    int region = x / region_width;
                    if (region > 9) region = 9;

                    // 计算该区域的灰度值 (0-255)
                    uint8_t gray = (region * 255) / 9;

                    // 转换为BGR666格式（6位）
                    uint8_t gray6 = (gray >> 2) & 0x3F;

                    int pixel_index = y * width + x;
                    dst8[pixel_index * 3 + 0] = gray6 << 2;  // B分量，左移2位填充到8位
                    dst8[pixel_index * 3 + 1] = gray6 << 2;  // G分量，左移2位填充到8位
                    dst8[pixel_index * 3 + 2] = gray6 << 2;  // R分量，左移2位填充到8位
                }
            }
        }
        break;
    default:
        {
            uint8_t r6 = 0, g6 = 0, b6 = 0;
            for (int i = 0; i < total_pixels; i++) {
                dst8[i * 3 + 0] = b6 << 2;  // B分量，左移2位填充到8位
                dst8[i * 3 + 1] = g6 << 2;  // G分量，左移2位填充到8位
                dst8[i * 3 + 2] = r6 << 2;  // R分量，左移2位填充到8位
            }
        }
        break;
    }
    return;
}

void copy_rgb565_centered(const void* display_data, void* m_framebuffer,
                          int src_w, int src_h, int dst_w, int dst_h)
{
    const uint16_t* src = (const uint16_t*)display_data;
    uint16_t*       dst = (uint16_t*)m_framebuffer;

    int copy_w = (src_w < dst_w) ? src_w : dst_w;
    int copy_h = (src_h < dst_h) ? src_h : dst_h;

    int offset_x = (dst_w - copy_w) / 2;
    int offset_y = (dst_h - copy_h) / 2;

    for (int y = 0; y < copy_h; ++y) {
        const uint16_t* src_row = src + y * src_w;
        uint16_t*       dst_row = dst + (offset_y + y) * dst_w + offset_x;
        memcpy(dst_row, src_row, copy_w * sizeof(uint16_t));
    }
    return;
}
void copy_rgb888_centered(const void* display_data, void* m_framebuffer,
                          int src_w, int src_h, int dst_w, int dst_h)
{
    // 空指针检查
    if (!display_data || !m_framebuffer || src_w <=0 || src_h <=0 || dst_w <=0 || dst_h <=0) {
        SV_LOG_ERROR("bsp.rgb", "copy_rgb888_centered: invalid parameters!");
        return;
    }

    const uint8_t* src = (const uint8_t*)display_data;
    uint8_t*       dst = (uint8_t*)m_framebuffer;

    int copy_w = (src_w < dst_w) ? src_w : dst_w;
    int copy_h = (src_h < dst_h) ? src_h : dst_h;

    int offset_x = (dst_w - copy_w) / 2;
    int offset_y = (dst_h - copy_h) / 2;

    int src_stride = src_w * 3;
    int dst_stride = dst_w * 3;

    for (int y = 0; y < copy_h; ++y) {
        const uint8_t* src_row = src + y * src_stride;
        uint8_t* dst_row = dst + (offset_y + y) * dst_stride + offset_x * 3;

        for (int i = 0; i < copy_w * 3; i++) {
            dst_row[i] = src_row[i];
        }
    }
    return;
}

void rotate_and_map_rgb565(const void* display_data, void* m_framebuffer, int src_w, int src_h, int dst_w, int dst_h) {
    const uint16_t* src = (const uint16_t*)display_data;
    uint16_t* dst = (uint16_t*)m_framebuffer;

    const int offset_x = (dst_h - src_w) >> 1;

    int start_dy = offset_x;
    int end_dy = offset_x + src_w;

    if (start_dy < 0) start_dy = 0;
    if (end_dy > dst_h) end_dy = dst_h;

    const int src_stride = src_w;
    const int src_last_row_offset = (src_h - 1) * src_stride;

    for (int dy = start_dy; dy < end_dy; dy++) {
        int sx = dy - offset_x;
        const uint16_t* s_ptr = src + src_last_row_offset + sx;
        uint16_t* d_ptr = dst + (dy * dst_w);

        #pragma GCC unroll 4
        for (int i = 0; i < dst_w; i++) {
            *d_ptr++ = *s_ptr;
            s_ptr -= src_stride;
        }
    }
    return;
}

void rotate_and_map_bgr666_24b(const void* display_data, void* m_framebuffer, int src_w, int src_h, int dst_w, int dst_h) {
    const uint8_t* src = (const uint8_t*)display_data;
    uint8_t* dst = (uint8_t*)m_framebuffer;

    const int offset_x = (dst_h - src_w) >> 1;

    int start_dy = offset_x;
    int end_dy = offset_x + src_w;

    if (start_dy < 0) start_dy = 0;
    if (end_dy > dst_h) end_dy = dst_h;

    const int src_stride = src_w * 3; // BGR666_24b: 每像素3字节
    const int src_last_row_offset = (src_h - 1) * src_stride;

    for (int dy = start_dy; dy < end_dy; dy++) {
        int sx = dy - offset_x;
        const uint8_t* s_ptr = src + src_last_row_offset + sx * 3;
        uint8_t* d_ptr = dst + (dy * dst_w * 3);

        #pragma GCC unroll 4
        for (int i = 0; i < dst_w; i++) {
            // 复制3字节（B、G、R顺序）
            d_ptr[0] = s_ptr[0]; // B
            d_ptr[1] = s_ptr[1]; // G
            d_ptr[2] = s_ptr[2]; // R
            d_ptr += 3;
            s_ptr -= src_stride;
        }
    }
    return;
}
// SX_MP_PORT_END: from base eef778c67c54cecae1de8d5c0fc7985b9cfd250f

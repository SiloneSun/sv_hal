// SX_MP_PORT_BEGIN: from base 7e2ad3bb6afed1e1fee15312314ebd414e18fc44, author yzw <yzw@seevision.cn>, local snapshot of sv_stream_demo/camera/ImageUtils.h
#ifndef __IMAGE_UTILS_H__
#define __IMAGE_UTILS_H__

#include <cstdlib>
#include <cstdint>
#include <cstring>

void sperator_yuyv(const uint8_t* yuyv_image, uint8_t* y_image, uint8_t* u_image, uint8_t* v_image, int32_t image_width, int32_t image_height);

void sperator_nv12(const uint8_t* nv12_y_image, const  uint8_t* nv12_uv_image, uint8_t* y_image, uint8_t* u_image, uint8_t* v_image,
        int32_t image_width, int32_t image_height);

void sperator_nv21(const uint8_t* nv21_y_image, const uint8_t* nv21_uv_image, uint8_t* y_image, uint8_t* u_image, uint8_t* v_image,
        int32_t image_width, int32_t image_height);

void sperator_yv12(const uint8_t* yv12_y_image, const uint8_t* yv12_u_image, const uint8_t* yv12_v_image, uint8_t* y_image, uint8_t* u_image,
        uint8_t* v_image, int32_t image_width, int32_t image_height);

void combine_yuyv(const uint8_t* y_image, const uint8_t* u_image, const uint8_t* v_image, uint8_t* yuyv_image, int32_t image_width, int32_t image_height);

void combine_nv12(const uint8_t* y_image, const uint8_t* u_image, const uint8_t* v_image, uint8_t* nv12_y_image, uint8_t* nv12_uv_image,
        int32_t image_width, int32_t image_height);

void combine_nv21(const uint8_t* y_image, uint8_t* u_image, uint8_t* v_image, uint8_t* nv21_y_image, uint8_t* nv21_uv_image,
        int32_t image_width, int32_t image_height);

void combine_yv12(const uint8_t* y_image, const uint8_t* u_image, const uint8_t* v_image, uint8_t* yv12_y_image, uint8_t* yv12_u_image, uint8_t* yv12_v_image,
        int32_t image_width, int32_t image_height);

void image_copy(const uint8_t* src, uint8_t* dst, int32_t sw, int32_t sh, int32_t dw, int32_t dh, int32_t depth, int32_t x, int32_t y);

void image_resize(const uint8_t* srcImage, uint8_t* dstImage, int32_t srcWidth, int32_t srcHeight, int32_t srcStride,
        int32_t dstWidth, int32_t dstHeight, int32_t dstStride);

void image_resize_16(const uint16_t* srcImage, uint16_t* dstImage, int32_t srcWidth, int32_t srcHeight, int32_t srcStride,
        int32_t dstWidth, int32_t dstHeight, int32_t dstStride);

void image_resize_uv(const uint8_t* srcUVImage, uint8_t* dstUVImage, int32_t srcWidth, int32_t srcHeight, int32_t srcStride,
        int32_t dstWidth, int32_t dstHeight, int32_t dstStride);

void image_resize_yuv(const uint8_t* srcYImage, const uint8_t* srcUVImage, uint8_t* dstYImage, uint8_t* dstUVImage,
        int32_t srcWidth, int32_t srcHeight, int32_t srcStride, int32_t dstWidth, int32_t dstHeight, int32_t dstStride);

void image_down_scale1(const uint8_t* srcImage, uint8_t* dstImage, int32_t* dstLineBuffer, int32_t srcWidth, int32_t srcHeight,
        int32_t dstWidth, int32_t dstHeight);

void image_down_scale1(const uint16_t* srcImage, uint16_t* dstImage, int32_t* dstLineBuffer, int32_t srcWidth, int32_t srcHeight,
        int32_t dstWidth, int32_t dstHeight);

void image_down_scale2(const uint8_t* srcImage1, const uint8_t* srcImage2, uint8_t* dstImage1, uint8_t* dstImage2, int32_t* dstLineBuffer,
        int32_t srcWidth, int32_t srcHeight, int32_t dstWidth, int32_t dstHeight);

void image_down_scale_yuv444(const uint8_t* srcImage, uint8_t* dstImage, int32_t* dstLineBuffer, int32_t srcWidth, int32_t srcHeight,
        int32_t dstWidth, int32_t dstHeight);

void image_down_scale_yuyv(const uint8_t* srcImage, uint8_t* dstImage, int32_t* dstLineBuffer, int32_t srcWidth, int32_t srcHeight,
        int32_t dstWidth, int32_t dstHeight);

void image_down_scale_yuyv_fast(const uint8_t* srcImage, uint8_t* dstImage, int32_t* dstLineBuffer, int32_t srcWidth, int32_t srcHeight,
        int32_t dstWidth, int32_t dstHeight);

void image_down_scale_nv12(const uint8_t* srcYImage, const uint8_t* srcUVImage, uint8_t* dstImage, int32_t* dstLineBuffer, int32_t srcWidth, int32_t srcHeight,
        int32_t dstWidth, int32_t dstHeight);

void convert_yuv_to_hue(const uint8_t* yImage, const uint8_t* uImage, const uint8_t* vImage, uint8_t* hueImage, int32_t size, int32_t binSize);

void rgba8888_to_rgb888_premultiplied(const uint8_t *rgba, int width, int height, uint8_t *rgb, int rgba_stride, int rgb_stride);

#endif /* __IMAGE_UTILS_H__ */
// SX_MP_PORT_END: from base 7e2ad3bb6afed1e1fee15312314ebd414e18fc44

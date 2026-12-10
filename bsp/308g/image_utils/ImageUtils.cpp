// SX_MP_PORT_BEGIN: from base 7e2ad3bb6afed1e1fee15312314ebd414e18fc44, author yzw <yzw@seevision.cn>, local snapshot of sv_stream_demo/camera/ImageUtils.cpp
#include "ImageUtils.h"
#include "MathUtils.h"

void sperator_yuyv(const uint8_t* yuyv_image, uint8_t* y_image, uint8_t* u_image, uint8_t* v_image, int32_t image_width, int32_t image_height)
{
    int32_t size = image_width * image_height / 2;

    while (size--) {
        *(y_image++) = *(yuyv_image++);
        *(u_image++) = *(yuyv_image++);
        *(y_image++) = *(yuyv_image++);
        *(v_image++) = *(yuyv_image++);
    }
    return;
}

void sperator_nv12(const uint8_t* nv12_y_image, const uint8_t* nv12_uv_image, uint8_t* y_image, uint8_t* u_image, uint8_t* v_image,
        int32_t image_width, int32_t image_height)
{
    int32_t size = image_width * image_height / 4;

    memcpy(y_image, nv12_y_image, image_width * image_height);
    while (size--) {
        *(u_image++) = *(nv12_uv_image++);
        *(v_image++) = *(nv12_uv_image++);
    }
    return;
}

void sperator_nv21(const uint8_t* nv21_y_image, const uint8_t* nv21_uv_image, uint8_t* y_image, uint8_t* u_image, uint8_t* v_image,
        int32_t image_width,int32_t image_height)
{
    int32_t size = image_width * image_height / 4;

    memcpy(y_image, nv21_y_image, image_width * image_height);
    while (size--) {
        *(u_image++) = *(nv21_uv_image++);
        *(v_image++) = *(nv21_uv_image++);
    }
    return;
}

void sperator_yv12(const uint8_t* yv12_y_image, const uint8_t* yv12_u_image, const uint8_t* yv12_v_image, uint8_t* y_image, uint8_t* u_image,
        uint8_t* v_image, int32_t image_width, int32_t image_height)
{
    int32_t size = image_width * image_height;

    memcpy(y_image, yv12_y_image, size);
    memcpy(u_image, yv12_u_image, size / 4);
    memcpy(v_image, yv12_v_image, size / 4);
    return;
}

void combine_yuyv(const uint8_t* y_image, const uint8_t* u_image, const uint8_t* v_image, uint8_t* yuyv_image, int32_t image_width, int32_t image_height)
{
    int32_t size = image_width * image_height / 2;

    while (size--) {
        *(yuyv_image++) = *(y_image++);
        *(yuyv_image++) = *(u_image++);
        *(yuyv_image++) = *(y_image++);
        *(yuyv_image++) = *(v_image++);
    }
    return;
}

void combine_nv12(const uint8_t* y_image, const uint8_t* u_image, const uint8_t* v_image, uint8_t* nv12_y_image, uint8_t* nv12_uv_image,
        int32_t image_width, int32_t image_height)
{
    int32_t size = image_width * image_height / 4;

    memcpy(nv12_y_image, y_image, image_width * image_height);
    while (size--) {
        *(nv12_uv_image++) = *(u_image++);
        *(nv12_uv_image++) = *(v_image++);
    }
    return;
}

void combine_nv21(const uint8_t* y_image, const uint8_t* u_image, const uint8_t* v_image, uint8_t* nv21_y_image, uint8_t* nv21_uv_image,
        int32_t image_width, int32_t image_height)
{
    int32_t size = image_width * image_height / 4;

    memcpy(nv21_y_image, y_image, image_width * image_height);
    while (size--) {
        *(nv21_uv_image++) = *(v_image++);
        *(nv21_uv_image++) = *(u_image++);
    }
    return;
}

void combine_yv12(const uint8_t* y_image, const uint8_t* u_image, const uint8_t* v_image, uint8_t* yv12_y_image, uint8_t* yv12_u_image,
        uint8_t* yv12_v_image, int32_t image_width, int32_t image_height)
{
    memcpy(yv12_y_image, y_image, image_width * image_height);
    memcpy(yv12_u_image, u_image, image_width * image_height / 4);
    memcpy(yv12_v_image, v_image, image_width * image_height / 4);
    return;
}

void image_copy(const uint8_t* src, uint8_t* dst, int32_t sw, int32_t sh, int32_t dw, int32_t dh, int32_t depth, int32_t x, int32_t y)
{
    int32_t src_left = 0, src_top = 0, dst_left = 0, dst_top = 0, dst_right = iclamp_func(x + sw, 0, dw), dst_bottom = iclamp_func(y + sh, 0, dh);
    int32_t rect_width = 0, rect_height = 0, rect_stride = 0, uoff = 0, voff = 0, i = 0;

    if (x > 0) {
        src_left = 0;
        dst_left = x;
    } else {
        src_left = -x;
        dst_left = 0;
    }
    if (y > 0) {
        src_top = 0;
        dst_top = y;
    } else {
        src_top = -y;
        dst_top = 0;
    }
    rect_width = dst_right - dst_left;
    rect_height = dst_bottom - dst_top;
    rect_stride = rect_width * depth;
    for (i = 0; i < rect_height; i++) {
        uoff = (src_top + i) * sw * depth + src_left * depth;
        voff = (dst_top + i) * dw * depth + dst_left * depth;
        memcpy(dst + voff, src + uoff, rect_stride);
    }
    return;
}

#define SWAP(ptr1, ptr2, temp)        \
    temp = ptr1;                      \
    ptr1 = ptr2;                      \
    ptr2 = temp;

static void bilinear_interp_filter(const uint8_t* srcImage, uint16_t* dstImage, int32_t len, int32_t* leftIdx, int32_t* rightIdx, uint16_t* weight,
        int32_t shift)
{
    int32_t i;

    for (i = 0; i < len - 8; i += 8) {
        *(dstImage++) = ((1 << shift) - weight[i])     * srcImage[leftIdx[i]] + weight[i] * srcImage[rightIdx[i]];
        *(dstImage++) = ((1 << shift) - weight[i + 1]) * srcImage[leftIdx[i + 1]] + weight[i + 1] * srcImage[rightIdx[i + 1]];
        *(dstImage++) = ((1 << shift) - weight[i + 2]) * srcImage[leftIdx[i + 2]] + weight[i + 2] * srcImage[rightIdx[i + 2]];
        *(dstImage++) = ((1 << shift) - weight[i + 3]) * srcImage[leftIdx[i + 3]] + weight[i + 3] * srcImage[rightIdx[i + 3]];
        *(dstImage++) = ((1 << shift) - weight[i + 4]) * srcImage[leftIdx[i + 4]] + weight[i + 4] * srcImage[rightIdx[i + 4]];
        *(dstImage++) = ((1 << shift) - weight[i + 5]) * srcImage[leftIdx[i + 5]] + weight[i + 5] * srcImage[rightIdx[i + 5]];
        *(dstImage++) = ((1 << shift) - weight[i + 6]) * srcImage[leftIdx[i + 6]] + weight[i + 6] * srcImage[rightIdx[i + 6]];
        *(dstImage++) = ((1 << shift) - weight[i + 7]) * srcImage[leftIdx[i + 7]] + weight[i + 7] * srcImage[rightIdx[i + 7]];
    }
    for (; i < len; ++i) {
        *(dstImage++) = ((1 << shift) - weight[i]) * srcImage[leftIdx[i]] + weight[i] * srcImage[rightIdx[i]];
    }
    return;
}

void image_resize(const uint8_t* srcImage, uint8_t* dstImage, int32_t srcWidth, int32_t srcHeight, int32_t srcStride,
        int32_t dstWidth, int32_t dstHeight, int32_t dstStride)
{
    int32_t i = 0, j = 0, upIdx = 0, downIdx = 0, preUpIdx = 0, preDownIdx = 0, shift = 8;
    float hScaleRatio = srcWidth / (float)(dstWidth), vScaleRatio = srcHeight / (float)(dstHeight), pos = 0;
    uint16_t *rowLine1 = (uint16_t*)malloc(dstWidth * sizeof(uint16_t));
    uint16_t *rowLine2 = (uint16_t*)malloc(dstWidth * sizeof(uint16_t));
    uint16_t *hWeight = (uint16_t*)malloc(dstWidth * sizeof(uint16_t));
    int32_t *hLeftIdx = (int32_t*)malloc(dstWidth * sizeof(int32_t));
    int32_t *hRightIdx = (int32_t*)malloc(dstWidth * sizeof(int32_t));
    uint16_t *upLinePtr = NULL, *downLinePtr = NULL, *tempPtr = NULL, v_weight = 0;
    uint8_t* ptr = NULL;

    for (i = 0; i < dstWidth; i++) {
        pos = (i + 0.5f) * hScaleRatio;
        hLeftIdx[i] = (int32_t)(fmax_func(pos - 0.5f, 0));
        hRightIdx[i] = (int32_t)(fmin_func(pos + 0.5f, (float)srcWidth - 1));
        hWeight[i] = (uint16_t)(fabs_func(pos - 0.5f - hLeftIdx[i]) * (1 << shift));
    }
    preUpIdx = -1;
    preDownIdx = -1;
    upLinePtr = rowLine1;
    downLinePtr = rowLine2;
    for (j = 0; j < dstHeight; j++) {
        pos = (j + 0.5f) * vScaleRatio;
        upIdx = (int32_t)(fmax_func(pos - 0.5f, 0));
        downIdx = (int32_t)(fmin_func(pos + 0.5f, (float)srcHeight - 1));
        v_weight = (uint16_t)(fabs_func(pos - 0.5f - upIdx) * (1 << shift));

        if (upIdx == preUpIdx && downIdx == preDownIdx) {
        } else if (upIdx == preDownIdx) {
            SWAP(upLinePtr, downLinePtr, tempPtr);
            bilinear_interp_filter(srcImage + srcStride * downIdx, downLinePtr, dstWidth, hLeftIdx, hRightIdx, hWeight, shift);
        } else {
            bilinear_interp_filter(srcImage + srcStride * upIdx, upLinePtr, dstWidth, hLeftIdx, hRightIdx, hWeight, shift);
            bilinear_interp_filter(srcImage + srcStride * downIdx, downLinePtr, dstWidth, hLeftIdx, hRightIdx, hWeight, shift);
        }
        ptr = dstImage + dstStride * j;
        for (i = 0; i < dstWidth - 8; i += 8) {
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i + 0] + v_weight * downLinePtr[i + 0]) >> (2 * shift));
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i + 1] + v_weight * downLinePtr[i + 1]) >> (2 * shift));
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i + 2] + v_weight * downLinePtr[i + 2]) >> (2 * shift));
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i + 3] + v_weight * downLinePtr[i + 3]) >> (2 * shift));
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i + 4] + v_weight * downLinePtr[i + 4]) >> (2 * shift));
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i + 5] + v_weight * downLinePtr[i + 5]) >> (2 * shift));
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i + 6] + v_weight * downLinePtr[i + 6]) >> (2 * shift));
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i + 7] + v_weight * downLinePtr[i + 7]) >> (2 * shift));
        }
        for (; i < dstWidth; i++) {
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i] + v_weight * downLinePtr[i]) >> (2 * shift));
        }
        preUpIdx = upIdx;
        preDownIdx = downIdx;
    }
    free(rowLine1);
    free(rowLine2);
    free(hWeight);
    free(hLeftIdx);
    free(hRightIdx);
    return;
}

static void bilinear_interp_filter_16(const uint16_t* srcImage, uint32_t* dstImage, int32_t len, int32_t* leftIdx, int32_t* rightIdx, uint16_t* weight,
        int32_t shift)
{
    int32_t i;

    for (i = 0; i < len - 8; i += 8) {
        *(dstImage++) = ((1 << shift) - weight[i])     * srcImage[leftIdx[i]] + weight[i] * srcImage[rightIdx[i]];
        *(dstImage++) = ((1 << shift) - weight[i + 1]) * srcImage[leftIdx[i + 1]] + weight[i + 1] * srcImage[rightIdx[i + 1]];
        *(dstImage++) = ((1 << shift) - weight[i + 2]) * srcImage[leftIdx[i + 2]] + weight[i + 2] * srcImage[rightIdx[i + 2]];
        *(dstImage++) = ((1 << shift) - weight[i + 3]) * srcImage[leftIdx[i + 3]] + weight[i + 3] * srcImage[rightIdx[i + 3]];
        *(dstImage++) = ((1 << shift) - weight[i + 4]) * srcImage[leftIdx[i + 4]] + weight[i + 4] * srcImage[rightIdx[i + 4]];
        *(dstImage++) = ((1 << shift) - weight[i + 5]) * srcImage[leftIdx[i + 5]] + weight[i + 5] * srcImage[rightIdx[i + 5]];
        *(dstImage++) = ((1 << shift) - weight[i + 6]) * srcImage[leftIdx[i + 6]] + weight[i + 6] * srcImage[rightIdx[i + 6]];
        *(dstImage++) = ((1 << shift) - weight[i + 7]) * srcImage[leftIdx[i + 7]] + weight[i + 7] * srcImage[rightIdx[i + 7]];
    }
    for (; i < len; ++i) {
        *(dstImage++) = ((1 << shift) - weight[i]) * srcImage[leftIdx[i]] + weight[i] * srcImage[rightIdx[i]];
    }
    return;
}

void image_resize_16(const uint16_t* srcImage, uint16_t* dstImage, int32_t srcWidth, int32_t srcHeight, int32_t srcStride,
        int32_t dstWidth, int32_t dstHeight, int32_t dstStride)
{
    int32_t i = 0, j = 0, upIdx = 0, downIdx = 0, preUpIdx = 0, preDownIdx = 0, shift = 8;
    float hScaleRatio = srcWidth / (float)(dstWidth), vScaleRatio = srcHeight / (float)(dstHeight), pos = 0;
    uint32_t *rowLine1 = (uint32_t*)malloc(dstWidth * sizeof(uint32_t));
    uint32_t *rowLine2 = (uint32_t*)malloc(dstWidth * sizeof(uint32_t));
    uint16_t *hWeight = (uint16_t*)malloc(dstWidth * sizeof(uint16_t));
    int32_t *hLeftIdx = (int32_t*)malloc(dstWidth * sizeof(int32_t));
    int32_t *hRightIdx = (int32_t*)malloc(dstWidth * sizeof(int32_t));
    uint32_t *upLinePtr = NULL, *downLinePtr = NULL, *tempPtr = NULL;
    uint16_t v_weight = 0;
    uint16_t* ptr = NULL;

    for (i = 0; i < dstWidth; i++) {
        pos = (i + 0.5f) * hScaleRatio;
        hLeftIdx[i] = (int32_t)(fmax_func(pos - 0.5f, 0));
        hRightIdx[i] = (int32_t)(fmin_func(pos + 0.5f, (float)srcWidth - 1));
        hWeight[i] = (uint32_t)(fabs_func(pos - 0.5f - hLeftIdx[i]) * (1 << shift));
    }
    preUpIdx = -1;
    preDownIdx = -1;
    upLinePtr = rowLine1;
    downLinePtr = rowLine2;
    for (j = 0; j < dstHeight; j++) {
        pos = (j + 0.5f) * vScaleRatio;
        upIdx = (int32_t)(fmax_func(pos - 0.5f, 0));
        downIdx = (int32_t)(fmin_func(pos + 0.5f, (float)srcHeight - 1));
        v_weight = (uint32_t)(fabs_func(pos - 0.5f - upIdx) * (1 << shift));

        if (upIdx == preUpIdx && downIdx == preDownIdx) {
        } else if (upIdx == preDownIdx) {
            SWAP(upLinePtr, downLinePtr, tempPtr);
            bilinear_interp_filter_16(srcImage + srcStride * downIdx, downLinePtr, dstWidth, hLeftIdx, hRightIdx, hWeight, shift);
        } else {
            bilinear_interp_filter_16(srcImage + srcStride * upIdx, upLinePtr, dstWidth, hLeftIdx, hRightIdx, hWeight, shift);
            bilinear_interp_filter_16(srcImage + srcStride * downIdx, downLinePtr, dstWidth, hLeftIdx, hRightIdx, hWeight, shift);
        }
        ptr = dstImage + dstStride * j;
        for (i = 0; i < dstWidth - 8; i += 8) {
            *(ptr++) = (uint16_t)((((1 << shift) - v_weight) * upLinePtr[i + 0] + v_weight * downLinePtr[i + 0]) >> (2 * shift));
            *(ptr++) = (uint16_t)((((1 << shift) - v_weight) * upLinePtr[i + 1] + v_weight * downLinePtr[i + 1]) >> (2 * shift));
            *(ptr++) = (uint16_t)((((1 << shift) - v_weight) * upLinePtr[i + 2] + v_weight * downLinePtr[i + 2]) >> (2 * shift));
            *(ptr++) = (uint16_t)((((1 << shift) - v_weight) * upLinePtr[i + 3] + v_weight * downLinePtr[i + 3]) >> (2 * shift));
            *(ptr++) = (uint16_t)((((1 << shift) - v_weight) * upLinePtr[i + 4] + v_weight * downLinePtr[i + 4]) >> (2 * shift));
            *(ptr++) = (uint16_t)((((1 << shift) - v_weight) * upLinePtr[i + 5] + v_weight * downLinePtr[i + 5]) >> (2 * shift));
            *(ptr++) = (uint16_t)((((1 << shift) - v_weight) * upLinePtr[i + 6] + v_weight * downLinePtr[i + 6]) >> (2 * shift));
            *(ptr++) = (uint16_t)((((1 << shift) - v_weight) * upLinePtr[i + 7] + v_weight * downLinePtr[i + 7]) >> (2 * shift));
        }
        for (; i < dstWidth; i++) {
            *(ptr++) = (uint16_t)((((1 << shift) - v_weight) * upLinePtr[i] + v_weight * downLinePtr[i]) >> (2 * shift));
        }
        preUpIdx = upIdx;
        preDownIdx = downIdx;
    }
    free(rowLine1);
    free(rowLine2);
    free(hWeight);
    free(hLeftIdx);
    free(hRightIdx);
    return;
}

void image_resize_uv(const uint8_t* srcUVImage, uint8_t* dstUVImage, int32_t srcWidth, int32_t srcHeight, int32_t srcStride,
        int32_t dstWidth, int32_t dstHeight, int32_t dstStride)
{
    if (0 != (srcWidth & 1) || 0 != (srcHeight & 1) || 0 != (srcStride & 1) || 0 != (dstWidth & 1) || 0 != (dstHeight & 1) || 0 != (dstStride & 1)) {
        return;
    }
    int32_t srcUWidth = srcWidth / 2, srcUHeight = srcHeight / 2, dstUWidth = dstWidth / 2, dstUHeight = dstHeight / 2;
    int32_t i = 0, j = 0, leftIdx = 0, rightIdx = 0, upIdx = 0, downIdx = 0, preUpIdx = 0, preDownIdx = 0, shift = 8;
    float hScaleRatio = srcWidth / (float)(dstWidth), vScaleRatio = srcHeight / (float)(dstHeight), pos = 0;
    uint16_t *rowLine1 = (uint16_t*)malloc(dstWidth * sizeof(uint16_t));
    uint16_t *rowLine2 = (uint16_t*)malloc(dstWidth * sizeof(uint16_t));
    uint16_t *hWeight = (uint16_t*)malloc(dstWidth * sizeof(uint16_t));
    int32_t *hLeftIdx = (int32_t*)malloc(dstWidth * sizeof(int32_t));
    int32_t *hRightIdx = (int32_t*)malloc(dstWidth * sizeof(int32_t));
    uint16_t *upLinePtr = NULL, *downLinePtr = NULL, *tempPtr = NULL, v_weight = 0;
    uint8_t* ptr = NULL;

    for (i = 0; i < dstUWidth; i++) {
        j = i * 2;
        pos = (i + 0.5f) * hScaleRatio;
        leftIdx = (int32_t)(fmax_func(pos - 0.5f, 0));
        rightIdx = (int32_t)(fmin_func(pos + 0.5f, (float)srcUWidth - 1));
        hWeight[j + 1] = hWeight[j] = (uint16_t)(fabs_func(pos - 0.5f - leftIdx) * (1 << shift));
        hLeftIdx[j] = leftIdx * 2;
        hLeftIdx[j + 1] = leftIdx * 2 + 1;
        hRightIdx[j] = rightIdx * 2;
        hRightIdx[j + 1] = rightIdx * 2 + 1;
    }
    preUpIdx = -1;
    preDownIdx = -1;
    upLinePtr = rowLine1;
    downLinePtr = rowLine2;
    for (j = 0; j < dstUHeight; j++) {
        pos = (j + 0.5f) * vScaleRatio;
        upIdx = (int32_t)(fmax_func(pos - 0.5f, 0));
        downIdx = (int32_t)(fmin_func(pos + 0.5f, (float)srcUHeight - 1));
        v_weight = (uint16_t)(fabs_func(pos - 0.5f - upIdx) * (1 << shift));

        if (upIdx == preUpIdx && downIdx == preDownIdx) {
        } else if (upIdx == preDownIdx) {
            SWAP(upLinePtr, downLinePtr, tempPtr);
            bilinear_interp_filter(srcUVImage + srcStride * downIdx, downLinePtr, dstWidth, hLeftIdx, hRightIdx, hWeight, shift);
        } else {
            bilinear_interp_filter(srcUVImage + srcStride * upIdx, upLinePtr, dstWidth, hLeftIdx, hRightIdx, hWeight, shift);
            bilinear_interp_filter(srcUVImage + srcStride * downIdx, downLinePtr, dstWidth, hLeftIdx, hRightIdx, hWeight, shift);
        }
        ptr = dstUVImage + dstStride * j;
        for (i = 0; i < dstWidth - 8; i += 8) {
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i + 0] + v_weight * downLinePtr[i + 0]) >> (2 * shift));
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i + 1] + v_weight * downLinePtr[i + 1]) >> (2 * shift));
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i + 2] + v_weight * downLinePtr[i + 2]) >> (2 * shift));
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i + 3] + v_weight * downLinePtr[i + 3]) >> (2 * shift));
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i + 4] + v_weight * downLinePtr[i + 4]) >> (2 * shift));
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i + 5] + v_weight * downLinePtr[i + 5]) >> (2 * shift));
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i + 6] + v_weight * downLinePtr[i + 6]) >> (2 * shift));
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i + 7] + v_weight * downLinePtr[i + 7]) >> (2 * shift));
        }
        for (; i < dstWidth; i++) {
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i] + v_weight * downLinePtr[i]) >> (2 * shift));
        }
        preUpIdx = upIdx;
        preDownIdx = downIdx;
    }
    free(rowLine1);
    free(rowLine2);
    free(hWeight);
    free(hLeftIdx);
    free(hRightIdx);
    return;
}

void image_resize_yuv(const uint8_t* srcYImage, const uint8_t* srcUVImage, uint8_t* dstYImage, uint8_t* dstUVImage,
        int32_t srcWidth, int32_t srcHeight, int32_t srcStride, int32_t dstWidth, int32_t dstHeight, int32_t dstStride)
{
    if (0 != (srcWidth & 1) || 0 != (srcHeight & 1) || 0 != (srcStride & 1) || 0 != (dstWidth & 1) || 0 != (dstHeight & 1) || 0 != (dstStride & 1)) {
        return;
    }
    int32_t srcUWidth = srcWidth / 2, srcUHeight = srcHeight / 2, dstUWidth = dstWidth / 2, dstUHeight = dstHeight / 2;
    int32_t i = 0, j = 0, leftIdx = 0, rightIdx = 0, upIdx = 0, downIdx = 0, preUpIdx = 0, preDownIdx = 0, shift = 8;
    float hScaleRatio = srcWidth / (float)(dstWidth), vScaleRatio = srcHeight / (float)(dstHeight), pos = 0;
    uint16_t *rowLine1 = (uint16_t*)malloc(dstWidth * sizeof(uint16_t));
    uint16_t *rowLine2 = (uint16_t*)malloc(dstWidth * sizeof(uint16_t));
    uint16_t *hWeight = (uint16_t*)malloc(dstWidth * sizeof(uint16_t));
    int32_t *hLeftIdx = (int32_t*)malloc(dstWidth * sizeof(int32_t));
    int32_t *hRightIdx = (int32_t*)malloc(dstWidth * sizeof(int32_t));
    uint16_t *upLinePtr = NULL, *downLinePtr = NULL, *tempPtr = NULL, v_weight = 0;
    uint8_t* ptr = NULL;

    for (i = 0; i < dstWidth; i++) {
        pos = (i + 0.5f) * hScaleRatio;
        hLeftIdx[i] = (int32_t)(fmax_func(pos - 0.5f, 0));
        hRightIdx[i] = (int32_t)(fmin_func(pos + 0.5f, (float)srcWidth - 1));
        hWeight[i] = (uint16_t)(fabs_func(pos - 0.5f - hLeftIdx[i]) * (1 << shift));
    }
    preUpIdx = -1;
    preDownIdx = -1;
    upLinePtr = rowLine1;
    downLinePtr = rowLine2;
    for (j = 0; j < dstHeight; j++) {
        pos = (j + 0.5f) * vScaleRatio;
        upIdx = (int32_t)(fmax_func(pos - 0.5f, 0));
        downIdx = (int32_t)(fmin_func(pos + 0.5f, (float)srcHeight - 1));
        v_weight = (uint16_t)(fabs_func(pos - 0.5f - upIdx) * (1 << shift));

        if (upIdx == preUpIdx && downIdx == preDownIdx) {
        } else if (upIdx == preDownIdx) {
            SWAP(upLinePtr, downLinePtr, tempPtr);
            bilinear_interp_filter(srcYImage + srcStride * downIdx, downLinePtr, dstWidth, hLeftIdx, hRightIdx, hWeight, shift);
        } else {
            bilinear_interp_filter(srcYImage + srcStride * upIdx, upLinePtr, dstWidth, hLeftIdx, hRightIdx, hWeight, shift);
            bilinear_interp_filter(srcYImage + srcStride * downIdx, downLinePtr, dstWidth, hLeftIdx, hRightIdx, hWeight, shift);
        }
        ptr = dstYImage + dstStride * j;
        for (i = 0; i < dstWidth - 8; i += 8) {
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i + 0] + v_weight * downLinePtr[i + 0]) >> (2 * shift));
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i + 1] + v_weight * downLinePtr[i + 1]) >> (2 * shift));
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i + 2] + v_weight * downLinePtr[i + 2]) >> (2 * shift));
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i + 3] + v_weight * downLinePtr[i + 3]) >> (2 * shift));
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i + 4] + v_weight * downLinePtr[i + 4]) >> (2 * shift));
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i + 5] + v_weight * downLinePtr[i + 5]) >> (2 * shift));
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i + 6] + v_weight * downLinePtr[i + 6]) >> (2 * shift));
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i + 7] + v_weight * downLinePtr[i + 7]) >> (2 * shift));
        }
        for (; i < dstWidth; i++) {
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i] + v_weight * downLinePtr[i]) >> (2 * shift));
        }
        preUpIdx = upIdx;
        preDownIdx = downIdx;
    }

    for (i = 0; i < dstUWidth; i++) {
        j = i * 2;
        pos = (i + 0.5f) * hScaleRatio;
        leftIdx = (int32_t)(fmax_func(pos - 0.5f, 0));
        rightIdx = (int32_t)(fmin_func(pos + 0.5f, (float)srcUWidth - 1));
        hWeight[j + 1] = hWeight[j] = (uint16_t)(fabs_func(pos - 0.5f - leftIdx) * (1 << shift));
        hLeftIdx[j] = leftIdx * 2;
        hLeftIdx[j + 1] = leftIdx * 2 + 1;
        hRightIdx[j] = rightIdx * 2;
        hRightIdx[j + 1] = rightIdx * 2 + 1;
    }
    preUpIdx = -1;
    preDownIdx = -1;
    upLinePtr = rowLine1;
    downLinePtr = rowLine2;
    for (j = 0; j < dstUHeight; j++) {
        pos = (j + 0.5f) * vScaleRatio;
        upIdx = (int32_t)(fmax_func(pos - 0.5f, 0));
        downIdx = (int32_t)(fmin_func(pos + 0.5f, (float)srcUHeight - 1));
        v_weight = (uint16_t)(fabs_func(pos - 0.5f - upIdx) * (1 << shift));

        if (upIdx == preUpIdx && downIdx == preDownIdx) {
        } else if (upIdx == preDownIdx) {
            SWAP(upLinePtr, downLinePtr, tempPtr);
            bilinear_interp_filter(srcUVImage + srcStride * downIdx, downLinePtr, dstWidth, hLeftIdx, hRightIdx, hWeight, shift);
        } else {
            bilinear_interp_filter(srcUVImage + srcStride * upIdx, upLinePtr, dstWidth, hLeftIdx, hRightIdx, hWeight, shift);
            bilinear_interp_filter(srcUVImage + srcStride * downIdx, downLinePtr, dstWidth, hLeftIdx, hRightIdx, hWeight, shift);
        }
        ptr = dstUVImage + dstStride * j;
        for (i = 0; i < dstWidth - 8; i += 8) {
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i + 0] + v_weight * downLinePtr[i + 0]) >> (2 * shift));
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i + 1] + v_weight * downLinePtr[i + 1]) >> (2 * shift));
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i + 2] + v_weight * downLinePtr[i + 2]) >> (2 * shift));
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i + 3] + v_weight * downLinePtr[i + 3]) >> (2 * shift));
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i + 4] + v_weight * downLinePtr[i + 4]) >> (2 * shift));
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i + 5] + v_weight * downLinePtr[i + 5]) >> (2 * shift));
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i + 6] + v_weight * downLinePtr[i + 6]) >> (2 * shift));
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i + 7] + v_weight * downLinePtr[i + 7]) >> (2 * shift));
        }
        for (; i < dstWidth; i++) {
            *(ptr++) = (uint8_t)((((1 << shift) - v_weight) * upLinePtr[i] + v_weight * downLinePtr[i]) >> (2 * shift));
        }
        preUpIdx = upIdx;
        preDownIdx = downIdx;
    }

    free(rowLine1);
    free(rowLine2);
    free(hWeight);
    free(hLeftIdx);
    free(hRightIdx);
    return;
}

static void image_half_scale(const uint8_t* src, uint8_t* dst, int32_t width, int32_t height)
{
    int32_t line0 = 0, line1 = 0, i = 0, j = 0;

    for (i = 0; i < height; i += 2) {
        line0 = i * width;
        line1 = line0 + width;
        for (j = 0; j < width; j += 2) {
            *(dst++) = ((src[line0] + src[line0 + 1] + src[line1] + src[line1 + 1]) >> 2);
            line0 += 2;
            line1 += 2;
        }
    }
    return;
}

static void image_half_scale(const uint16_t* src, uint16_t* dst, int32_t width, int32_t height)
{
    int32_t line0 = 0, line1 = 0, i = 0, j = 0;

    for (i = 0; i < height; i += 2) {
        line0 = i * width;
        line1 = line0 + width;
        for (j = 0; j < width; j += 2) {
            *(dst++) = ((src[line0] + src[line0 + 1] + src[line1] + src[line1 + 1]) >> 2);
            line0 += 2;
            line1 += 2;
        }
    }
    return;
}

void image_down_scale1(const uint8_t* srcImage, uint8_t* dstImage, int32_t* dstLineBuffer, int32_t srcWidth, int32_t srcHeight,
        int32_t dstWidth, int32_t dstHeight)
{
    int32_t uoff = 0, voff = 0;

    const float precision = 0.01f;
    float scale_x = srcWidth / (float)dstWidth;
    float scale_y = srcHeight / (float)dstHeight;

    if (scale_x == scale_y && -precision < scale_x - 2.f && scale_x - 2.f < precision) {
        image_half_scale(srcImage, dstImage, srcWidth, srcHeight);
        return;
    }

    for (int32_t i = 0; i < dstWidth; i++) {
        dstLineBuffer[i] = (int32_t)(i * scale_x);
    }
    for (int32_t i = 0; i < dstHeight; i++) {
        uoff = (int32_t)(i * scale_y);
        uoff *= srcWidth;
        for (int32_t j = 0; j < dstWidth; j++) {
            voff = dstLineBuffer[j];
            *(dstImage++) = *(srcImage + uoff + voff);
        }
    }
    return;
}

void image_down_scale1(const uint16_t* srcImage, uint16_t* dstImage, int32_t* dstLineBuffer, int32_t srcWidth, int32_t srcHeight,
        int32_t dstWidth, int32_t dstHeight)
{
    int32_t uoff = 0, voff = 0;

    const float precision = 0.01f;
    float scale_x = srcWidth / (float)dstWidth;
    float scale_y = srcHeight / (float)dstHeight;

    if (scale_x == scale_y && -precision < scale_x - 2.f && scale_x - 2.f < precision) {
        image_half_scale(srcImage, dstImage, srcWidth, srcHeight);
        return;
    }

    for (int32_t i = 0; i < dstWidth; i++) {
        dstLineBuffer[i] = (int32_t)(i * scale_x);
    }
    for (int32_t i = 0; i < dstHeight; i++) {
        uoff = (int32_t)(i * scale_y);
        uoff *= srcWidth;
        for (int32_t j = 0; j < dstWidth; j++) {
            voff = dstLineBuffer[j];
            *(dstImage++) = *(srcImage + uoff + voff);
        }
    }
    return;
}

void image_down_scale2(const uint8_t* srcImage1, const uint8_t* srcImage2, uint8_t* dstImage1, uint8_t* dstImage2, int32_t* dstLineBuffer,
        int32_t srcWidth, int32_t srcHeight, int32_t dstWidth, int32_t dstHeight)
{
    int32_t uoff = 0, voff = 0, woff = 0;

    const float precision = 0.01f;
    float scale_x = srcWidth / (float)dstWidth;
    float scale_y = srcHeight / (float)dstHeight;

    if (scale_x == scale_y && -precision < scale_x - 2.f && scale_x - 2.f < precision) {
        image_half_scale(srcImage1, dstImage1, srcWidth, srcHeight);
        image_half_scale(srcImage2, dstImage2, srcWidth, srcHeight);
        return;
    }

    for (int32_t i = 0; i < dstWidth; i++) {
        dstLineBuffer[i] = (int32_t)(i * scale_x);
    }

    for (int32_t i = 0; i < dstHeight; i++) {
        uoff = (int32_t)(i * scale_y);
        uoff *= srcWidth;
        for (int32_t j = 0; j < dstWidth; j++) {
            voff = dstLineBuffer[j];
            woff = uoff + voff;
            *(dstImage1++) = *(srcImage1 + woff);
            *(dstImage2++) = *(srcImage2 + woff);
        }
    }
    return;
}

void image_down_scale_yuv444(const uint8_t* srcImage, uint8_t* dstImage, int32_t* dstLineBuffer, int32_t srcWidth, int32_t srcHeight,
        int32_t dstWidth, int32_t dstHeight)
{
    int32_t uoff = 0, voff = 0;
    int32_t srcStride = srcWidth * 3;
    const uint8_t* src = srcImage;

    float scale_x = srcWidth / (float)dstWidth;
    float scale_y = srcHeight / (float)dstHeight;

    for (int32_t i = 0; i < dstWidth; i++) {
        dstLineBuffer[i] = (int32_t)(i * scale_x);
    }

    for (int32_t i = 0; i < dstHeight; i++) {
        uoff = (int32_t)(i * scale_y);
        src = srcImage + uoff * srcStride;
        for (int32_t j = 0; j < dstWidth; j++) {
            voff = dstLineBuffer[j] * 3;
            *dstImage++ = *(src + voff);
            *dstImage++ = *(src + voff + 1);
            *dstImage++ = *(src + voff + 2);
        }
    }
    return;
}

void image_down_scale_yuyv(const uint8_t* srcImage, uint8_t* dstImage, int32_t* dstLineBuffer, int32_t srcWidth, int32_t srcHeight,
        int32_t dstWidth, int32_t dstHeight)
{
    float scale_x = srcWidth / (float)dstWidth;
    float scale_y = srcHeight / (float)dstHeight;

    for (int32_t i = 0; i < dstWidth; i++) {
        dstLineBuffer[i] = (int32_t)(i * scale_x);
    }

    const uint8_t* src = srcImage;
    uint8_t u0 = 0, v0 = 0, u1 = 0, v1 = 0;
    int32_t uoff = 0, voff = 0;
    for (int32_t i = 0; i < dstHeight; i++) {
        uoff = (int32_t)(i * scale_y);
        src = srcImage + uoff * srcWidth * 2;
        for (int32_t j = 0; j < dstWidth; j += 2) {
            voff = dstLineBuffer[j];
            u0 = (voff & 1) == 0 ? src[voff * 2 + 1] : src[voff * 2 - 1];
            v0 = (voff & 1) == 0 ? src[voff * 2 + 3] : src[voff * 2 + 1];

            *dstImage++ = src[voff * 2];

            voff = dstLineBuffer[j + 1];
            u1 = (voff & 1) == 0 ? src[voff * 2 + 1] : src[voff * 2 - 1];
            v1 = (voff & 1) == 0 ? src[voff * 2 + 3] : src[voff * 2 + 1];

            *dstImage++ = (u0 + u1) >> 1;
            *dstImage++ = src[voff * 2];
            *dstImage++ = (v0 + v1) >> 1;
        }
    }
    return;
}

void image_down_scale_yuyv_fast(const uint8_t* srcImage, uint8_t* dstImage, int32_t* dstLineBuffer, int32_t srcWidth, int32_t srcHeight,
        int32_t dstWidth, int32_t dstHeight)
{
    float scale_x = srcWidth / (float)dstWidth;
    float scale_y = srcHeight / (float)dstHeight;

    for (int32_t i = 0; i < dstWidth; i++) {
        dstLineBuffer[i] = (int32_t)(i * scale_x) & (-2); // align down to 2
    }

    const uint8_t* src = srcImage;
    uint8_t u0 = 0, v0 = 0, u1 = 0, v1 = 0;
    int32_t uoff = 0, voff = 0;
    for (int32_t i = 0; i < dstHeight; i++) {
        uoff = (int32_t)(i * scale_y);
        src = srcImage + uoff * srcWidth * 2;
        for (int32_t j = 0; j < dstWidth; j += 2) {
            voff = dstLineBuffer[j];
            u0 = src[voff * 2 + 1];
            v0 = src[voff * 2 + 3];

            *dstImage++ = src[voff * 2];

            voff = dstLineBuffer[j + 1];
            u1 = src[voff * 2 + 1];
            v1 = src[voff * 2 + 3];

            *dstImage++ = (u0 + u1) >> 1;
            *dstImage++ = src[voff * 2];
            *dstImage++ = (v0 + v1) >> 1;
        }
    }
    return;
}

void image_down_scale_nv12(const uint8_t* srcYImage, const uint8_t* srcUVImage, uint8_t* dstImage, int32_t* dstLineBuffer, int32_t srcWidth, int32_t srcHeight,
        int32_t dstWidth, int32_t dstHeight)
{
    float scale_x = srcWidth / (float)dstWidth;
    float scale_y = srcHeight / (float)dstHeight;

    for (int32_t i = 0; i < dstWidth; i++) {
        dstLineBuffer[i] = (int32_t)(i * scale_x);
    }

    int32_t dstUWidth = dstWidth / 2, dstUHeight = dstHeight / 2;
    int32_t uoff = 0, voff = 0;

    for (int32_t i = 0; i < dstHeight; i++) {
        uoff = (int32_t)(i * scale_y);
        uoff *= srcWidth;
        for (int32_t j = 0; j < dstWidth; j++) {
            voff = dstLineBuffer[j];
            *dstImage++ = *(srcYImage + uoff + voff);
        }
    }

    for (int32_t i = 0; i < dstUHeight; i++) {
        uoff = (int32_t)(i * scale_y);
        uoff *= srcWidth;
        for (int32_t j = 0; j < dstUWidth; j++) {
            voff = dstLineBuffer[j] * 2;
            *dstImage++ = *(srcUVImage + uoff + voff);
            *dstImage++ = *(srcUVImage + uoff + voff + 1);
        }
    }
    return;
}

static inline int32_t clamp_func(int32_t v) {
    return v < 0 ? 0 : v > 255 ? 255 : v;
}

void convert_yuv_to_hue(const uint8_t* yImage, const uint8_t* uImage, const uint8_t* vImage, uint8_t* hueImage, int32_t size, int32_t binSize)
{
    int32_t y = 0, u = 0, v = 0, r = 0, g = 0, b = 0, c_max = 0, c_min = 0, h = 0;
    float c_delta = 0;

    while (size--) {
        y = *(yImage++) << 8;
        u = *(uImage++) - 128;
        v = *(vImage++) - 128;

        r = clamp_func((y + 359 * v) >> 8);
        g = clamp_func((y - 88 * u - 183 * v) >> 8);
        b = clamp_func((y + 454 * u) >> 8);

        c_max = r > g ? (r > b ? r : b) : (g > b ? g : b);
        c_min = r < g ? (r < b ? r : b) : (g < b ? g : b);
        c_delta = (float)(c_max - c_min);

        if (c_delta > 0) {
            if (c_max == r) {
                h = (int32_t)(60 * (g - b) / c_delta);
            } else if (c_max == g) {
                h = (int32_t)(60 * ((b - r) / c_delta) + 120);
            } else {
                h = (int32_t)(60 * ((r - g) / c_delta) + 240);
            }
        } else {
            h = 0;
        }
        h = h < 0 ? h + 360 : h;
        h = h / binSize;
        *(hueImage++) = h;
    }
    return;
}

void rgba8888_to_rgb888_premultiplied(const uint8_t *rgba, int width, int height, uint8_t *rgb, int rgba_stride, int rgb_stride)
{
    for (int y = 0; y < height; ++y) {
        const uint8_t *src = rgba + y * rgba_stride;
        uint8_t *dst = rgb + y * rgb_stride;

        for (int x = 0; x < width; ++x) {
            uint8_t R = src[0];
            uint8_t G = src[1];
            uint8_t B = src[2];
            uint8_t A = src[3];

            uint8_t out_R = (R * A) / 255;
            uint8_t out_G = (G * A) / 255;
            uint8_t out_B = (B * A) / 255;

            dst[0] = out_R;
            dst[1] = out_G;
            dst[2] = out_B;

            src += 4;
            dst += 3;
        }
    }
    return;
}

// SX_MP_PORT_END: from base 7e2ad3bb6afed1e1fee15312314ebd414e18fc44

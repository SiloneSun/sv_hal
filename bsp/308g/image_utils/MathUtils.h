// SX_MP_PORT_BEGIN: from base acee63d3d24a9b7b8f0f45e91aa0f05a27ca50bd, author sunxilong <sunxilong@seevision.cn>, local snapshot of sv_stream_demo/camera/MathUtils.h
#ifndef __MATH_UTILS_H__
#define __MATH_UTILS_H__

#include <cstdlib>
#include <cstdint>
#include <cmath>

static inline int32_t iabs_func(int32_t v)
{
    return v < 0 ? -v : v;
}

static inline int32_t imax_func(int32_t x, int32_t y)
{
    return x > y ? x : y;
}

static inline int32_t imin_func(int32_t x, int32_t y)
{
    return x < y ? x : y;
}

static inline int32_t iclamp_func(int32_t v, int32_t min, int32_t max)
{
    return (v < min ? min : v > max ? max : v);
}

static inline float fabs_func(float v)
{
    return v < 0 ? -v : v;
}

static inline float fmax_func(float x, float y)
{
    return x > y ? x : y;
}

static inline float fmin_func(float x, float y)
{
    return x < y ? x : y;
}

static inline float fclamp_func(float v, float min, float max)
{
    return (v < min ? min : v > max ? max : v);
}

#endif /* __MATH_UTILS_H__ */
// SX_MP_PORT_END: from base acee63d3d24a9b7b8f0f45e91aa0f05a27ca50bd

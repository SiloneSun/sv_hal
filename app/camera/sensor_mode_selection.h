#ifndef SX_APP_SENSOR_MODE_SELECTION_H
#define SX_APP_SENSOR_MODE_SELECTION_H

#include "hal/hal_sensor.h"
#include <cmath>

namespace sx_app {

// 自适应使用严格 16:9/9:16，选择覆盖请求帧率的最大输出模式；
// 同尺寸优先较低的可用帧率，不拿 ROI 或交换宽高冒充 Sensor 输出。
inline std::int32_t select_adaptive_sensor_mode(const std::vector<hal::sensor_mode>& modes,
    bool landscape, std::uint32_t fps_num, std::uint32_t fps_den, hal::sensor_mode& selected)
{
    if (!fps_num || !fps_den) { return hal::CONTROL_INVALID_ARGUMENT; }
    constexpr std::uint32_t kLandscapeWidth = 16, kLandscapeHeight = 9;
    const auto aspect_width = landscape ? kLandscapeWidth : kLandscapeHeight;
    const auto aspect_height = landscape ? kLandscapeHeight : kLandscapeWidth;
    const hal::sensor_mode* best = nullptr;
    for (const auto& mode : modes) {
        if (!mode.width || !mode.height || !mode.fps_num || !mode.fps_den ||
            std::uint64_t(mode.width) * aspect_height != std::uint64_t(mode.height) * aspect_width ||
            std::uint64_t(mode.fps_num) * fps_den < std::uint64_t(fps_num) * mode.fps_den) { continue; }
        const auto pixels = std::uint64_t(mode.width) * mode.height;
        const auto best_pixels = best ? std::uint64_t(best->width) * best->height : 0;
        if (!best || pixels > best_pixels || (pixels == best_pixels &&
            std::uint64_t(mode.fps_num) * best->fps_den < std::uint64_t(best->fps_num) * mode.fps_den)) {
            best = &mode;
        }
    }
    if (!best) { return hal::CONTROL_UNSUPPORTED; }
    selected = *best;
    return hal::CONTROL_OK;
}

inline bool sensor_mode_covers(const hal::sensor_mode& mode, const hal::sensor_mode& target)
{
    return target.width && target.height && target.fps_num && target.fps_den &&
        mode.width >= target.width && mode.height >= target.height &&
        mode.fps_num && mode.fps_den &&
        std::uint64_t(mode.fps_num) * target.fps_den >=
            std::uint64_t(target.fps_num) * mode.fps_den;
}

// 先拒绝不足目标尺寸/帧率的项，再按比例误差、像素数、帧率排序。
// 并列时保留列表中的首项，不自动交换宽高或旋转图像。
inline std::int32_t select_sensor_mode(const std::vector<hal::sensor_mode>& modes,
                                      const hal::sensor_mode& target, hal::sensor_mode& selected)
{
    if (!target.width || !target.height || !target.fps_num || !target.fps_den) {
        return hal::CONTROL_INVALID_ARGUMENT;
    }
    const hal::sensor_mode* best = nullptr;
    long double best_error = 0;
    for (const auto& mode : modes) {
        if (!sensor_mode_covers(mode, target)) { continue; }
        const auto error = std::fabs(static_cast<long double>(mode.width) / mode.height -
                                     static_cast<long double>(target.width) / target.height);
        const auto pixels = std::uint64_t(mode.width) * mode.height;
        const auto best_pixels = best ? std::uint64_t(best->width) * best->height : 0;
        if (!best || error < best_error ||
            (error == best_error && (pixels < best_pixels ||
             (pixels == best_pixels && std::uint64_t(mode.fps_num) * best->fps_den <
                                      std::uint64_t(best->fps_num) * mode.fps_den)))) {
            best = &mode;
            best_error = error;
        }
    }
    if (!best) { return hal::CONTROL_UNSUPPORTED; }
    selected = *best;
    return hal::CONTROL_OK;
}

}
#endif

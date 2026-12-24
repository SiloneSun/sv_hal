#ifndef HAL_VIDEO_SELECTION_H
#define HAL_VIDEO_SELECTION_H
#include "hal_venc.h"
#include "hal_sensor.h"
#include "hal_scl.h"
#include <utility>
namespace hal {
// 只描述视频编码规格选择，不包含录像文件、App状态或平台类型。
enum class video_size_selection { automatic_maximum, explicit_size };
enum class video_bitrate_selection { recommended, explicit_bitrate };

// 编码意图与具体执行参数分开，由规格选择函数解析。
struct video_encode_request {
    video_size_selection size_selection = video_size_selection::automatic_maximum;
    video_bitrate_selection bitrate_selection = video_bitrate_selection::recommended;
    hal::venc_config encoder{
        hal::video_codec::H264,
        0, 0, // 自动最大时忽略；指定尺寸时必须匹配筛选后的候选项。
        30, 1,
        hal::rate_control_mode::CBR,
        0, // bit/s；推荐模式取表内值，显式模式必须提供非零值。
        30
    };
};

enum class video_direction { landscape, portrait };

struct video_selection_context {
    video_direction direction = video_direction::landscape;
    // 调用方提供当前或待采用模式的实际输出规格，不能使用 ROI。
    hal::sensor_mode sensor;
    hal::scl_output_capabilities scl_capabilities;
};

struct resolved_video_encoding {
    video_encode_request request;
    venc_config encoder;
};
inline std::int32_t validate_video_request(const video_encode_request& request)
{
    const auto& config = request.encoder;
    if ((request.size_selection != video_size_selection::automatic_maximum &&
         request.size_selection != video_size_selection::explicit_size) ||
        (request.bitrate_selection != video_bitrate_selection::recommended &&
         request.bitrate_selection != video_bitrate_selection::explicit_bitrate) ||
        (config.codec != hal::video_codec::H264 && config.codec != hal::video_codec::H265 &&
         config.codec != hal::video_codec::MJPEG) ||
        !config.fps_num || !config.fps_den || config.rate_control != hal::rate_control_mode::CBR ||
        (config.codec != hal::video_codec::MJPEG && !config.gop_frames) ||
        (request.bitrate_selection == video_bitrate_selection::explicit_bitrate && !config.bitrate_bps) ||
        (request.size_selection == video_size_selection::explicit_size && (!config.width || !config.height))) {
        return hal::CONTROL_INVALID_ARGUMENT;
    }
    return hal::CONTROL_OK;
}
namespace video_selection_detail {

inline bool direction_matches(std::uint32_t width, std::uint32_t height, video_direction direction)
{
    return direction == video_direction::landscape ? width > height : height > width;
}

inline std::int32_t validate_selection_request(const video_encode_request& request,
                                       const video_selection_context& context)
{
    const auto& config = request.encoder;
    const auto& sensor = context.sensor;
    const auto& caps = context.scl_capabilities;
    if ((request.size_selection != video_size_selection::automatic_maximum &&
         request.size_selection != video_size_selection::explicit_size) ||
        (request.bitrate_selection != video_bitrate_selection::recommended &&
         request.bitrate_selection != video_bitrate_selection::explicit_bitrate) ||
        (context.direction != video_direction::landscape &&
         context.direction != video_direction::portrait) ||
        (config.codec != hal::video_codec::H264 && config.codec != hal::video_codec::H265 &&
         config.codec != hal::video_codec::MJPEG) ||
        !config.fps_num || !config.fps_den || config.rate_control != hal::rate_control_mode::CBR ||
        (config.codec != hal::video_codec::MJPEG && !config.gop_frames) ||
        (request.bitrate_selection == video_bitrate_selection::explicit_bitrate && !config.bitrate_bps) ||
        !sensor.width || !sensor.height || !sensor.fps_num || !sensor.fps_den ||
        !caps.min_width || !caps.min_height || caps.max_width < caps.min_width ||
        caps.max_height < caps.min_height || !caps.width_alignment || !caps.height_alignment) {
        return hal::CONTROL_INVALID_ARGUMENT;
    }
    if (request.size_selection == video_size_selection::explicit_size &&
        (!config.width || !config.height || !direction_matches(config.width, config.height, context.direction))) {
        return hal::CONTROL_INVALID_ARGUMENT;
    }
    return hal::CONTROL_OK;
}

inline bool profile_matches(const hal::venc_profile& profile, const video_encode_request& request,
                     const video_selection_context& context)
{
    const auto& config = request.encoder;
    const auto& sensor = context.sensor;
    const auto& caps = context.scl_capabilities;
    if (!profile.width || !profile.height || !profile.fps_num || !profile.fps_den ||
        profile.codec != config.codec || !direction_matches(profile.width, profile.height, context.direction) ||
        std::uint64_t(profile.fps_num) * config.fps_den != std::uint64_t(config.fps_num) * profile.fps_den ||
        std::uint64_t(sensor.fps_num) * config.fps_den < std::uint64_t(config.fps_num) * sensor.fps_den ||
        std::uint64_t(profile.width) * sensor.height != std::uint64_t(profile.height) * sensor.width ||
        profile.width > sensor.width || profile.height > sensor.height ||
        profile.width < caps.min_width || profile.width > caps.max_width ||
        profile.height < caps.min_height || profile.height > caps.max_height ||
        profile.width % caps.width_alignment || profile.height % caps.height_alignment ||
        (request.bitrate_selection == video_bitrate_selection::recommended && !profile.recommended_bitrate_bps)) {
        return false;
    }
    return true;
}

}

inline std::int32_t filter_video_profiles(const video_encode_request& request,
    const video_selection_context& context, const std::vector<hal::venc_profile>& candidates,
    std::vector<hal::venc_profile>& supported)
{
    const auto status = video_selection_detail::validate_selection_request(request, context);
    if (status != hal::CONTROL_OK) { return status; }
    std::vector<hal::venc_profile> filtered;
    for (const auto& profile : candidates) {
        if (video_selection_detail::profile_matches(profile, request, context)) { filtered.push_back(profile); }
    }
    if (filtered.empty()) { return hal::CONTROL_UNSUPPORTED; }
    supported.swap(filtered);
    return hal::CONTROL_OK;
}

inline std::int32_t select_video_encoding(const video_encode_request& request,
    const video_selection_context& context, const std::vector<hal::venc_profile>& candidates,
    resolved_video_encoding& result)
{
    std::vector<hal::venc_profile> supported;
    const auto status = filter_video_profiles(request, context, candidates, supported);
    if (status != hal::CONTROL_OK) { return status; }
    const hal::venc_profile* selected = nullptr;
    for (const auto& profile : supported) {
        if (request.size_selection == video_size_selection::explicit_size &&
            (profile.width != request.encoder.width || profile.height != request.encoder.height)) { continue; }
        if (!selected || std::uint64_t(profile.width) * profile.height >
                         std::uint64_t(selected->width) * selected->height) { selected = &profile; }
    }
    if (!selected) { return hal::CONTROL_UNSUPPORTED; }
    resolved_video_encoding resolved;
    resolved.request = request;
    resolved.encoder = request.encoder;
    resolved.encoder.width = selected->width;
    resolved.encoder.height = selected->height;
    if (request.bitrate_selection == video_bitrate_selection::recommended) {
        resolved.encoder.bitrate_bps = selected->recommended_bitrate_bps;
    }
    result = std::move(resolved);
    return hal::CONTROL_OK;
}

}
#endif

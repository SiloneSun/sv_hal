#include "recording_selection.h"
#include <utility>

namespace sx_app {
std::int32_t validate_recording_request(const recording_request& request)
{
    const auto& config = request.encoder;
    if ((request.size_selection != recording_size_selection::automatic_maximum &&
         request.size_selection != recording_size_selection::explicit_size) ||
        (request.bitrate_selection != recording_bitrate_selection::recommended &&
         request.bitrate_selection != recording_bitrate_selection::explicit_bitrate) ||
        (config.codec != hal::video_codec::H264 && config.codec != hal::video_codec::H265 &&
         config.codec != hal::video_codec::MJPEG) ||
        !config.fps_num || !config.fps_den || config.rate_control != hal::rate_control_mode::CBR ||
        (config.codec != hal::video_codec::MJPEG && !config.gop_frames) ||
        (request.bitrate_selection == recording_bitrate_selection::explicit_bitrate && !config.bitrate_bps) ||
        (request.size_selection == recording_size_selection::explicit_size && (!config.width || !config.height))) {
        return hal::CONTROL_INVALID_ARGUMENT;
    }
    return hal::CONTROL_OK;
}
namespace {

bool direction_matches(std::uint32_t width, std::uint32_t height, recording_direction direction)
{
    return direction == recording_direction::landscape ? width > height : height > width;
}

std::int32_t validate_selection_request(const recording_request& request,
                                       const recording_selection_context& context)
{
    const auto& config = request.encoder;
    const auto& sensor = context.sensor;
    const auto& caps = context.scl_capabilities;
    if ((request.size_selection != recording_size_selection::automatic_maximum &&
         request.size_selection != recording_size_selection::explicit_size) ||
        (request.bitrate_selection != recording_bitrate_selection::recommended &&
         request.bitrate_selection != recording_bitrate_selection::explicit_bitrate) ||
        (context.direction != recording_direction::landscape &&
         context.direction != recording_direction::portrait) ||
        (config.codec != hal::video_codec::H264 && config.codec != hal::video_codec::H265 &&
         config.codec != hal::video_codec::MJPEG) ||
        !config.fps_num || !config.fps_den || config.rate_control != hal::rate_control_mode::CBR ||
        (config.codec != hal::video_codec::MJPEG && !config.gop_frames) ||
        (request.bitrate_selection == recording_bitrate_selection::explicit_bitrate && !config.bitrate_bps) ||
        !sensor.width || !sensor.height || !sensor.fps_num || !sensor.fps_den ||
        !caps.min_width || !caps.min_height || caps.max_width < caps.min_width ||
        caps.max_height < caps.min_height || !caps.width_alignment || !caps.height_alignment) {
        return hal::CONTROL_INVALID_ARGUMENT;
    }
    if (request.size_selection == recording_size_selection::explicit_size &&
        (!config.width || !config.height || !direction_matches(config.width, config.height, context.direction))) {
        return hal::CONTROL_INVALID_ARGUMENT;
    }
    return hal::CONTROL_OK;
}

bool profile_matches(const hal::venc_profile& profile, const recording_request& request,
                     const recording_selection_context& context)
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
        (request.bitrate_selection == recording_bitrate_selection::recommended && !profile.recommended_bitrate_bps)) {
        return false;
    }
    return true;
}

}

std::int32_t filter_recording_profiles(const recording_request& request,
    const recording_selection_context& context, const std::vector<hal::venc_profile>& candidates,
    std::vector<hal::venc_profile>& supported)
{
    const auto status = validate_selection_request(request, context);
    if (status != hal::CONTROL_OK) { return status; }
    std::vector<hal::venc_profile> filtered;
    for (const auto& profile : candidates) {
        if (profile_matches(profile, request, context)) { filtered.push_back(profile); }
    }
    if (filtered.empty()) { return hal::CONTROL_UNSUPPORTED; }
    supported.swap(filtered);
    return hal::CONTROL_OK;
}

std::int32_t select_recording_config(const recording_request& request,
    const recording_selection_context& context, const std::vector<hal::venc_profile>& candidates,
    resolved_recording_config& result)
{
    std::vector<hal::venc_profile> supported;
    const auto status = filter_recording_profiles(request, context, candidates, supported);
    if (status != hal::CONTROL_OK) { return status; }
    const hal::venc_profile* selected = nullptr;
    for (const auto& profile : supported) {
        if (request.size_selection == recording_size_selection::explicit_size &&
            (profile.width != request.encoder.width || profile.height != request.encoder.height)) { continue; }
        if (!selected || std::uint64_t(profile.width) * profile.height >
                         std::uint64_t(selected->width) * selected->height) { selected = &profile; }
    }
    if (!selected) { return hal::CONTROL_UNSUPPORTED; }
    resolved_recording_config resolved;
    resolved.request = request;
    resolved.config.encoder = request.encoder;
    resolved.config.encoder.width = selected->width;
    resolved.config.encoder.height = selected->height;
    if (request.bitrate_selection == recording_bitrate_selection::recommended) {
        resolved.config.encoder.bitrate_bps = selected->recommended_bitrate_bps;
    }
    result = std::move(resolved);
    return hal::CONTROL_OK;
}

}

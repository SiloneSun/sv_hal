#include "app/camera/recording_selection.h"
#include <cstdlib>

namespace {
void check(bool condition)
{
    if (!condition) { std::abort(); }
    return;
}
}

int main()
{
    using namespace sx_app;
    const std::vector<hal::venc_profile> profiles{
        {hal::video_codec::H264, 1920, 1080, 30, 1, 31457280},
        {hal::video_codec::H264, 3840, 2160, 30, 1, 83886080},
        {hal::video_codec::H264, 2688, 1512, 30, 1, 52428800},
        {hal::video_codec::H264, 1080, 1920, 30, 1, 31457280},
        {hal::video_codec::H265, 3840, 2160, 30, 1, 83886080}
    };
    recording_selection_context context{
        recording_direction::landscape, {3840, 2160, 30, 1},
        {16, 3840, 16, 2160, 2, 2, true, true}
    };
    recording_request request;
    check(validate_recording_request(request) == hal::CONTROL_OK);
    auto malformed = request;
    malformed.size_selection = recording_size_selection::explicit_size;
    check(validate_recording_request(malformed) == hal::CONTROL_INVALID_ARGUMENT);
    malformed = request;
    malformed.encoder.fps_den = 0;
    check(validate_recording_request(malformed) == hal::CONTROL_INVALID_ARGUMENT);
    resolved_recording_config result;
    check(select_recording_config(request, context, profiles, result) == hal::CONTROL_OK);
    check(result.config.encoder.width == 3840 && result.config.encoder.height == 2160);
    check(result.config.encoder.bitrate_bps == 83886080);
    check(result.request.size_selection == recording_size_selection::automatic_maximum);
    std::vector<hal::venc_profile> supported;
    check(filter_recording_profiles(request, context, profiles, supported) == hal::CONTROL_OK);
    check(supported.size() == 3);
    auto invalid_context = context;
    invalid_context.sensor.width = 0;
    check(filter_recording_profiles(request, invalid_context, profiles, supported) == hal::CONTROL_INVALID_ARGUMENT);
    check(supported.size() == 3);
    auto wrong_ratio = context;
    wrong_ratio.sensor = {4096, 3072, 30, 1};
    check(select_recording_config(request, wrong_ratio, profiles, result) == hal::CONTROL_UNSUPPORTED);
    check(result.config.encoder.width == 3840);

    request.size_selection = recording_size_selection::explicit_size;
    request.encoder.width = 1920;
    request.encoder.height = 1080;
    request.encoder.fps_num = 60;
    request.encoder.fps_den = 2;
    request.bitrate_selection = recording_bitrate_selection::explicit_bitrate;
    request.encoder.bitrate_bps = 20000000;
    check(select_recording_config(request, context, profiles, result) == hal::CONTROL_OK);
    check(result.config.encoder.width == 1920 && result.config.encoder.bitrate_bps == 20000000);
    const auto saved = result;
    request.encoder.width = 1080;
    request.encoder.height = 1920;
    check(select_recording_config(request, context, profiles, result) == hal::CONTROL_INVALID_ARGUMENT);
    check(result.config.encoder.width == saved.config.encoder.width &&
          result.request.encoder.width == saved.request.encoder.width);
    request.encoder.width = 1280;
    request.encoder.height = 720;
    check(select_recording_config(request, context, profiles, result) == hal::CONTROL_UNSUPPORTED);

    request = recording_request{};
    context.scl_capabilities.max_width = 1920;
    check(select_recording_config(request, context, profiles, result) == hal::CONTROL_OK);
    check(result.config.encoder.width == 1920);
    context.direction = recording_direction::portrait;
    // 当前公共源仍为横向：不能把方向一致但比例不匹配的项当成可用。
    check(select_recording_config(request, context, profiles, result) == hal::CONTROL_UNSUPPORTED);
    context.sensor = {1728, 3072, 30, 1};
    context.scl_capabilities.max_height = 2160;
    check(select_recording_config(request, context, profiles, result) == hal::CONTROL_OK);
    check(result.config.encoder.width == 1080 && result.config.encoder.height == 1920);
    context.sensor.fps_num = 15;
    check(select_recording_config(request, context, profiles, result) == hal::CONTROL_UNSUPPORTED);
    context.sensor.fps_num = 30;
    request.encoder.codec = hal::video_codec::MJPEG;
    check(select_recording_config(request, context, profiles, result) == hal::CONTROL_UNSUPPORTED);
    request = recording_request{};
    request.bitrate_selection = recording_bitrate_selection::explicit_bitrate;
    request.encoder.bitrate_bps = 0;
    check(select_recording_config(request, context, profiles, result) == hal::CONTROL_INVALID_ARGUMENT);
    request = recording_request{};
    context.scl_capabilities.width_alignment = 0;
    check(select_recording_config(request, context, profiles, result) == hal::CONTROL_INVALID_ARGUMENT);
    return 0;
}

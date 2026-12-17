#ifndef SX_APP_WEB_RECORDING_FORM_H
#define SX_APP_WEB_RECORDING_FORM_H

#include "app/control/camera_control.h"
#include <charconv>
#include <map>
#include <string>

namespace sx_app {
// HTTP表单的严格解析；不检查硬件候选，不改变camera配置。
inline bool parse_recording_form(const std::multimap<std::string, std::string>& fields, camera_command& command)
{
    for (const auto& field : fields) { if (fields.count(field.first) != 1) { return false; } }
    const auto operation = fields.find("operation");
    if (operation == fields.end()) { return false; }
    const bool query = command.operation == camera_operation::query_recording_capabilities;
    if (!query && command.operation != camera_operation::prepare_recording) { return fields.size() == 1; }
    if (fields.size() == 1) { return true; } // 兼容旧页面的默认请求。
    const auto get = [&fields](const char* key) -> std::string {
        const auto found = fields.find(key);
        return found == fields.end() ? std::string{} : found->second;
    };
    const auto number = [&get](const char* key, std::uint32_t& output) {
        const auto text = get(key);
        if (text.empty()) { return false; }
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), output);
        return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size();
    };
    auto& config = command.recording.encoder;
    const auto codec = get("codec");
    if (codec == "H264") { config.codec = hal::video_codec::H264; }
    else if (codec == "H265") { config.codec = hal::video_codec::H265; }
    else if (codec == "MJPEG") { config.codec = hal::video_codec::MJPEG; }
    else { return false; }
    if (!number("fps_num", config.fps_num) || !number("fps_den", config.fps_den) ||
        !config.fps_num || !config.fps_den) { return false; }
    command.capability_query = {config.codec, config.fps_num, config.fps_den};
    if (query) { return fields.size() == 4; }
    const auto size = get("size_mode");
    const auto bitrate = get("bitrate_mode");
    std::size_t expected = 6;
    if (size == "automatic") { command.recording.size_selection = recording_size_selection::automatic_maximum; }
    else if (size == "explicit") {
        command.recording.size_selection = recording_size_selection::explicit_size;
        if (!number("width", config.width) || !number("height", config.height) || !config.width || !config.height) { return false; }
        expected += 2;
    } else { return false; }
    if (bitrate == "recommended") { command.recording.bitrate_selection = recording_bitrate_selection::recommended; }
    else if (bitrate == "explicit") {
        command.recording.bitrate_selection = recording_bitrate_selection::explicit_bitrate;
        if (!number("bitrate_bps", config.bitrate_bps) || !config.bitrate_bps) { return false; }
        ++expected;
    } else { return false; }
    return fields.size() == expected;
}
}
#endif

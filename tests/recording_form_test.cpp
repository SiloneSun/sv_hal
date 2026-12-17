#include "app/web/recording_form.h"
#include <cstdlib>

namespace {
void check(bool value) { if (!value) { std::abort(); } return; }
}
int main()
{
    using namespace sx_app;
    camera_command command;
    command.operation = camera_operation::prepare_recording;
    std::multimap<std::string, std::string> fields{{"operation", "prepare_recording"},
        {"codec", "H265"}, {"fps_num", "30"}, {"fps_den", "1"},
        {"size_mode", "explicit"}, {"width", "1080"}, {"height", "1920"},
        {"bitrate_mode", "explicit"}, {"bitrate_bps", "31457280"}};
    check(parse_recording_form(fields, command));
    check(command.recording.encoder.codec == hal::video_codec::H265 &&
          command.recording.encoder.width == 1080 && command.recording.encoder.height == 1920 &&
          command.recording.encoder.bitrate_bps == 31457280 &&
          command.recording.size_selection == recording_size_selection::explicit_size);
    fields.emplace("width", "1920");
    check(!parse_recording_form(fields, command));
    fields.erase("width");fields.emplace("width", "-1");
    check(!parse_recording_form(fields, command));
    fields.erase("width");fields.emplace("width", "1080");
    fields.erase("bitrate_bps");fields.emplace("bitrate_bps", "4294967296");
    check(!parse_recording_form(fields, command));
    fields.erase("bitrate_bps");fields.emplace("bitrate_bps", "0");
    check(!parse_recording_form(fields, command));
    camera_command query;
    query.operation = camera_operation::query_recording_capabilities;
    const std::multimap<std::string,std::string> query_fields{{"operation","query_recording_capabilities"},
        {"codec","MJPEG"},{"fps_num","30"},{"fps_den","1"}};
    check(parse_recording_form(query_fields, query) && query.capability_query.codec == hal::video_codec::MJPEG);
    camera_command stop;
    stop.operation = camera_operation::stop_recording;
    check(!parse_recording_form(query_fields, stop));
    check(parse_recording_form({{"operation","stop_recording"}}, stop));
    return 0;
}

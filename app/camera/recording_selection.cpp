#include "recording_selection.h"
namespace sx_app {
std::int32_t validate_recording_request(const recording_request& request)
{
    return hal::validate_video_request(request);
}
std::int32_t filter_recording_profiles(const recording_request& request,
    const recording_selection_context& context, const std::vector<hal::venc_profile>& candidates,
    std::vector<hal::venc_profile>& supported)
{
    return hal::filter_video_profiles(request, context, candidates, supported);
}
std::int32_t select_recording_config(const recording_request& request,
    const recording_selection_context& context, const std::vector<hal::venc_profile>& candidates,
    resolved_recording_config& result)
{
    hal::resolved_video_encoding selected;
    const auto status = hal::select_video_encoding(request, context, candidates, selected);
    if (status == hal::CONTROL_OK) { result = {selected.request, {selected.encoder}}; }
    return status;
}
}

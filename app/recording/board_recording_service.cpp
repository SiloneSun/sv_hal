#include "board_recording_service.h"
#include "utils/logging.h"
#include <chrono>
#include <cstdlib>
#include <sys/stat.h>
#include <unistd.h>
namespace sx_app {
namespace { constexpr const char* kFeature = "board_recording"; }
board_recording_service::board_recording_service(hal::node_factory& f, hal::pipeline& p) : factory(f), graph(p) {}
board_recording_service::~board_recording_service()
{ if (release()) { SV_LOG_ERROR("recording", "Board recording cleanup failed"); } }
hal::av_recording_status board_recording_service::status() const
{
    const auto sink = std::dynamic_pointer_cast<hal::hal_av_recorder>(graph.get_node(hal::HW_TYPE_AV_RECORDER, hal::kDefaultNodeId));
    return sink ? sink->recording_status() : previous;
}
bool board_recording_service::resources_present() const { return graph.get_feature_status(kFeature).exists; }
int board_recording_service::start()
{
    if (resources_present()) { return hal::CONTROL_RESOURCE_BUSY; }
    const char* configured = std::getenv("SV_HAL_RECORDING_DIR");
    const std::string directory = configured && *configured ? configured : "/sdcard";
    struct stat metadata{};
    if (::stat(directory.c_str(), &metadata) || !S_ISDIR(metadata.st_mode)) { return hal::CONTROL_IO_ERROR; }
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    const auto stamp = std::chrono::duration_cast<std::chrono::microseconds>(now).count();
    const auto path = directory + "/sv_uvc_" + std::to_string(stamp) + "_" + std::to_string(::getpid()) + "_" + std::to_string(++sequence) + ".mp4";
    hal::audio_config audio;
    // 当前UAC若已准备，跟随已确认的MIC声道，不擅自修改共享源。
    const auto capture = std::dynamic_pointer_cast<hal::hal_audio_capture>(graph.get_node(hal::HW_TYPE_AUDIO_CAPTURE, hal::kDefaultNodeId));
    if (capture) { const int queried = capture->get_config(audio); if (queried) { return queried; } }
    int result = graph.prepare_av_recording(factory, path, audio);
    if (!result) { result = graph.start_feature(kFeature); }
    if (!result) {
        const auto encoder = std::dynamic_pointer_cast<hal::hal_venc>(graph.get_node(hal::HW_TYPE_VENC, hal::kDefaultNodeId));
        result = encoder ? encoder->request_keyframe() : hal::CONTROL_INVALID_STATE;
    }
    if (result) {
        const int cleanup = release();
        previous.state = hal::av_recording_state::failed; previous.error = result;
        if (cleanup) { SV_LOG_ERROR("recording", "Board start failed: status=%d cleanup=%d", result, cleanup); }
    }
    return result;
}
int board_recording_service::release()
{
    if (!resources_present()) { return hal::CONTROL_OK; }
    const int stopped = graph.stop_feature(kFeature);
    previous = status();
    if (stopped) { return stopped; }
    return graph.release_feature(kFeature);
}
int board_recording_service::stop()
{
    const int cleanup = release();
    return cleanup ? cleanup : previous.error;
}
}

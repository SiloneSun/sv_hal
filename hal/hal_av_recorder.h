#ifndef HAL_AV_RECORDER_H
#define HAL_AV_RECORDER_H
#include "hal_audio.h"
#include "hal_venc.h"
#include <string>
namespace hal {
// 两个逻辑输入：0为编码视频，1为原始PCM。AAC编码/队列/封装属于平台实现。
enum class av_recording_state : std::uint32_t { idle, waiting_keyframe, recording, stopping, completed, failed };
struct av_recording_status {
    av_recording_state state = av_recording_state::idle;
    int error = CONTROL_OK;
    bool active = false; // 接收、排空或收尾期间为true；failed不代表已释放。
    bool file_created = false;
    std::uint64_t video_frames = 0, audio_frames = 0;
    std::string path;
};
struct av_recorder_config {
    venc_config video;
    audio_config audio;
    std::string path;
};
class hal_av_recorder : public node {
public:
    hal_av_recorder() : node(2, 0) {}
    virtual int configure(const av_recorder_config&) = 0;
    virtual av_recording_status recording_status() const = 0;
};
}
#endif

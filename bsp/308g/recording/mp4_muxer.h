#ifndef BSP_308G_MP4_MUXER_H
#define BSP_308G_MP4_MUXER_H
#include "hal/hal_av_recorder.h"
#include <memory>
namespace bsp_308g {
// 工作线程独占：解析AnnexB、PCM分帧/AAC编码、MP4写入与收尾。
class mp4_muxer {
public:
    mp4_muxer();
    ~mp4_muxer();
    int open(const hal::av_recorder_config&);
    int video(const std::uint8_t*, std::size_t, std::uint64_t);
    int audio(const std::uint8_t*, std::size_t, std::uint64_t);
    int close(bool publish);
    std::uint64_t video_frames() const;
    std::uint64_t audio_frames() const;
    bool ready() const;
private:
    struct implementation;
    std::unique_ptr<implementation> impl;
};
}
#endif

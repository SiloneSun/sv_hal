#ifndef BSP_308G_AV_RECORDER_H
#define BSP_308G_AV_RECORDER_H
#include "hal/hal_av_recorder.h"
#include "encoded_consumer.h"
#include "bsp/308g/audio/pcm_consumer.h"
#include <memory>
namespace bsp_308g {
class av_recorder final : public encoded_consumer, public pcm_consumer {
public:
    av_recorder();
    ~av_recorder() override;
    int configure(const hal::av_recorder_config&);
    int start();
    int stop(); // 停止/排空成功不等于录像成功；文件错误通过status.error报告。
    hal::av_recording_status status() const;
    void receive_video(const std::uint8_t*, std::size_t, std::uint64_t) override;
    void receive_pcm(const std::uint8_t*, std::size_t) override;
    void receive_pcm_at(const std::uint8_t*, std::size_t, std::uint64_t) override;
    std::uint32_t pcm_input_port() const override { return 1; }
private:
    struct implementation;
    std::unique_ptr<implementation> impl;
};
}
#endif

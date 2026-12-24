#ifndef SIGMA_308_AV_RECORDER_H
#define SIGMA_308_AV_RECORDER_H
#include "hal/hal_av_recorder.h"
#include "hal_adaptor/sigma/sigma_308_endpoint.h"
#include "bsp/308g/recording/av_recorder.h"
namespace hal_adaptor {
class sigma_308_av_recorder final : public hal::hal_av_recorder, public sigma_308_endpoint,
    public bsp_308g::encoded_consumer, public bsp_308g::pcm_consumer {
public:
    int configure(const hal::av_recorder_config& c) override { return recorder.configure(c); }
    hal::av_recording_status recording_status() const override { return recorder.status(); }
    std::int8_t init() override { return 0; }
    std::int8_t deinit() override { return recorder.stop(); }
    std::int8_t start() override { return recorder.start(); }
    std::int8_t stop() override { return recorder.stop(); }
    std::int8_t start_with(sigma_308_element_control&) override { return start(); }
    std::int8_t stop_with(sigma_308_element_control&) override { return stop(); }
    std::uint32_t pcm_input_port() const override { return 1; }
    void receive_video(const std::uint8_t* p, std::size_t n, std::uint64_t pts) override
    { recorder.receive_video(p, n, pts); return; }
    void receive_pcm(const std::uint8_t* p, std::size_t n) override
    { recorder.receive_pcm(p, n); return; }
    void receive_pcm_at(const std::uint8_t* p, std::size_t n, std::uint64_t pts) override
    { recorder.receive_pcm_at(p, n, pts); return; }
private:
    bsp_308g::av_recorder recorder;
};
}
#endif

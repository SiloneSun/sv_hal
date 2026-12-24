#ifndef SIGMA_308_AUDIO_H
#define SIGMA_308_AUDIO_H
#include "hal/hal_audio.h"
#include <utility>
#include "hal_adaptor/sigma/sigma_308_endpoint.h"
#include "bsp/308g/audio/mic_capture.h"
#include "bsp/308g/audio/uac_runtime.h"
namespace hal_adaptor {
class sigma_308_audio_capture final : public hal::hal_audio_capture, public sigma_308_endpoint {
public:
    int set_config(const hal::audio_config& c) override { return capture.configure(c); }
    int get_config(hal::audio_config& c) const override { return capture.configuration(c); }
    int capture_status() const override { return capture.status(); }
    std::int8_t init() override { return capture.initialize(); }
    std::int8_t deinit() override { return capture.deinitialize(); }
    std::int8_t start() override { return capture.start(); }
    std::int8_t stop() override { return capture.stop(); }
    std::int8_t start_with(sigma_308_element_control&) override { return start(); }
    std::int8_t stop_with(sigma_308_element_control&) override { return stop(); }
protected:
    std::int8_t connect_next(hal::node&, std::uint32_t, std::uint32_t) override;
    std::int8_t disconnect_next(hal::node&, std::uint32_t, std::uint32_t) override;
private:
    bsp_308g::mic_capture capture;
};
class sigma_308_uac_sink final : public hal::hal_uac_sink, public sigma_308_endpoint, public bsp_308g::pcm_consumer {
public:
    explicit sigma_308_uac_sink(std::shared_ptr<bsp_308g::uac_runtime> runtime) : runtime(std::move(runtime)) {}
    int set_config(const hal::audio_config& c) override { return runtime->configure_sink(c); }
    hal::audio_stream_status stream_status() const override { return runtime->stream_status(); }
    std::int8_t init() override { return 0; }
    std::int8_t deinit() override { return runtime->stop_sink(); }
    std::int8_t start() override { return runtime->start_sink(); }
    std::int8_t stop() override { return runtime->stop_sink(); }
    std::int8_t start_with(sigma_308_element_control&) override { return start(); }
    std::int8_t stop_with(sigma_308_element_control&) override { return stop(); }
    void receive_pcm(const std::uint8_t* p, std::size_t n) override { runtime->receive_pcm(p, n); return; }
private:
    std::shared_ptr<bsp_308g::uac_runtime> runtime;
};
class sigma_308_uac_device final : public hal::uac_device {
public:
    explicit sigma_308_uac_device(std::shared_ptr<bsp_308g::uac_runtime> runtime) : runtime(std::move(runtime)) {}
    int prepare(hal::uac_event_handler& h, const hal::audio_config& c) override { return runtime->prepare(h, c); }
    int preparation_status() const override { return runtime->preparation_status(); }
    void request_release() override { runtime->request_release(); return; }
    int release() override { return runtime->release(); }
private:
    std::shared_ptr<bsp_308g::uac_runtime> runtime;
};
}
#endif

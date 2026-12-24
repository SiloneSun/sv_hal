#ifndef BSP_308G_UAC_RUNTIME_H
#define BSP_308G_UAC_RUNTIME_H
#include "hal/hal_audio.h"
#include "pcm_consumer.h"
#include <memory>
namespace bsp_308g {
class uac_runtime : public pcm_consumer {
public:
    uac_runtime();
    ~uac_runtime();
    int prepare(hal::uac_event_handler&, const hal::audio_config&);
    int preparation_status() const;
    void request_release();
    int release();
    int configure_sink(const hal::audio_config&);
    int start_sink();
    int stop_sink();
    hal::audio_stream_status stream_status() const;
    void receive_pcm(const std::uint8_t*, std::size_t) override;
private:
    struct implementation;
    std::unique_ptr<implementation> impl;
};
}
#endif

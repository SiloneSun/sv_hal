#ifndef BSP_308G_MIC_CAPTURE_H
#define BSP_308G_MIC_CAPTURE_H
#include "hal/hal_audio.h"
#include "pcm_consumer.h"
#include <memory>
namespace bsp_308g {
class mic_capture {
public:
    mic_capture();
    ~mic_capture();
    int configure(const hal::audio_config& config);
    int configuration(hal::audio_config& config) const;
    int initialize();
    int deinitialize();
    int start();
    int stop();
    int attach(pcm_consumer* consumer);
    int detach(pcm_consumer* consumer);
    int status() const;
private:
    struct implementation;
    std::unique_ptr<implementation> impl;
};
}
#endif

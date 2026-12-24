#include "sigma_308_audio.h"
namespace hal_adaptor {
std::int8_t sigma_308_audio_capture::connect_next(hal::node& next, std::uint32_t output, std::uint32_t input)
{
    auto* consumer = dynamic_cast<bsp_308g::pcm_consumer*>(&next);
    return output == 0 && consumer && input == consumer->pcm_input_port() ? capture.attach(consumer) : hal::CONTROL_UNSUPPORTED;
}
std::int8_t sigma_308_audio_capture::disconnect_next(hal::node& next, std::uint32_t output, std::uint32_t input)
{
    auto* consumer = dynamic_cast<bsp_308g::pcm_consumer*>(&next);
    return output == 0 && consumer && input == consumer->pcm_input_port() ? capture.detach(consumer) : hal::CONTROL_UNSUPPORTED;
}
}

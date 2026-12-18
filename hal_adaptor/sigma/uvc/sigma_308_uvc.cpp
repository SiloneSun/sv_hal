#include "sigma_308_uvc.h"
#include "bsp/308g/uvc/stream_sink.h"
#include <atomic>
namespace hal_adaptor {
sigma_308_uvc_device::~sigma_308_uvc_device() { request_release(); release(); }
int sigma_308_uvc_device::prepare(hal::uvc_event_handler& handler, const std::string& path)
{
    return runtime->start({
        [&handler](const bsp_308g::uvc_parameters& config) {
            return handler.start_stream({config.h264 ? hal::video_codec::H264 : hal::video_codec::MJPEG,
                config.width, config.height, config.fps, 1});
        },
        [&handler] { return handler.stop_stream(); },
        [&handler] { handler.request_keyframe(); },
        [&handler](unsigned target, unsigned query, unsigned char* data, std::size_t& length) {
            return handler.control(static_cast<hal::uvc_control_target>(target),
                static_cast<hal::uvc_control_query>(query), data, length);
        },
        [&handler] { handler.control_disconnected(); }}, path);
}
int sigma_308_uvc_device::preparation_status() const { return runtime->preparation_status(); }
void sigma_308_uvc_device::request_release() { runtime->request_stop(); return; }
int sigma_308_uvc_device::release() { return runtime->join(); }
sigma_308_uvc_sink::~sigma_308_uvc_sink() { stop(); }
std::int32_t sigma_308_uvc_sink::set_config(const hal::uvc_stream_config& value)
{
    if (sink || active) { return hal::CONTROL_INVALID_STATE; }
    if (!value.width || !value.height || !value.fps_num || !value.fps_den) { return hal::CONTROL_INVALID_ARGUMENT; }
    if (!runtime || !runtime->ready()) { return hal::CONTROL_WOULD_BLOCK; }
    if ((value.codec != hal::video_codec::MJPEG && value.codec != hal::video_codec::H264) ||
        std::uint64_t(value.fps_num) != std::uint64_t(30) * value.fps_den) { return hal::CONTROL_UNSUPPORTED; }
    config = value; configured = true;
    return hal::CONTROL_OK;
}
std::int8_t sigma_308_uvc_sink::init()
{
    if (sink) { return hal::CONTROL_OK; }
    if (!configured || !runtime->ready()) { return hal::CONTROL_INVALID_STATE; }
    static std::atomic<unsigned> sequence{0};
    sink = std::make_shared<bsp_308g::uvc_stream_sink>("hal308_uvc_" + std::to_string(sequence.fetch_add(1)),
        runtime, config.codec == hal::video_codec::H264);
    return hal::CONTROL_OK;
}
std::int8_t sigma_308_uvc_sink::start()
{
    if (!sink || active) { return hal::CONTROL_INVALID_STATE; }
    active = true;
    return sink->start() ? hal::CONTROL_OK : hal::CONTROL_IO_ERROR;
}
std::int8_t sigma_308_uvc_sink::stop()
{
    if (sink && !sink->stop()) { return hal::CONTROL_IO_ERROR; }
    active = false;
    return hal::CONTROL_OK;
}
std::int8_t sigma_308_uvc_sink::deinit()
{
    if (active || (sink && sink->get_inport(0)->is_connected())) { return hal::CONTROL_INVALID_STATE; }
    sink.reset();
    return hal::CONTROL_OK;
}
bool sigma_308_uvc_sink::get_input_endpoint(std::uint32_t port, bsp_308g::input_endpoint& endpoint) const
{
    if (port != 0 || !sink || active) { return false; }
    endpoint = {sink, 0, false, true, E_MI_SYS_BIND_TYPE_FRAME_BASE};
    return true;
}
}

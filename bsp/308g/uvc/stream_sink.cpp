#include "stream_sink.h"
namespace bsp_308g {
uvc_stream_sink::uvc_stream_sink(const std::string& name, std::shared_ptr<uvc_runtime> service, bool codec)
    : sv_element_customize(name, 1, 0), runtime(std::move(service)), h264(codec) {}
uvc_stream_sink::~uvc_stream_sink() { stop(); }
bool uvc_stream_sink::can_connected(std::shared_ptr<sv::sv_port_out> output, std::shared_ptr<sv::sv_port_in> input)
{
    return output && input && output->get_subtype() == (h264 ? sv::subtype_h264 : sv::subtype_jpeg);
}
bool uvc_stream_sink::start()
{
    if (m_started) { return true; }
    if (!runtime || !runtime->ready() || !get_inport(0)->is_connected()) { return false; }
    runtime->frames.start(h264);
    if (!sv::sv_element::start()) { runtime->frames.stop(); return false; }
    return true;
}
bool uvc_stream_sink::stop()
{
    if (m_started && !sv::sv_element::stop()) { return false; }
    if (runtime) { runtime->frames.stop(); }
    return true;
}
void uvc_stream_sink::data_cb_custom(int port, mem_pool::buf_ptr buffer)
{
    if (port == 0 && buffer && buffer->get_len() > 0) {
        try {
            runtime->frames.push({buffer, reinterpret_cast<const std::uint8_t*>(buffer->get_data()),
                static_cast<std::size_t>(buffer->get_len()), false});
        } catch (...) { runtime->frames.stop(); }
    }
    return;
}
}

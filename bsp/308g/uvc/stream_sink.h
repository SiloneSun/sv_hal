#ifndef BSP_308G_UVC_STREAM_SINK_H
#define BSP_308G_UVC_STREAM_SINK_H
#include "runtime.h"
#include "sv_element_customize.h"
namespace bsp_308g {
class uvc_stream_sink final : public sv::sv_element_customize {
public:
    uvc_stream_sink(const std::string& name, std::shared_ptr<uvc_runtime> runtime, bool h264);
    ~uvc_stream_sink() override;
    bool start() override;
    bool stop() override;
protected:
    bool can_connected(std::shared_ptr<sv::sv_port_out> output, std::shared_ptr<sv::sv_port_in> input) override;
    void data_cb_custom(int port, mem_pool::buf_ptr buffer) override;
private:
    std::shared_ptr<uvc_runtime> runtime;
    bool h264;
};
}
#endif

#ifndef SIGMA_308_UVC_H
#define SIGMA_308_UVC_H
#include "hal/hal_uvc.h"
#include "hal_adaptor/sigma/sigma_308_endpoint.h"
#include "bsp/308g/uvc/runtime.h"
namespace bsp_308g { class uvc_stream_sink; }
namespace hal_adaptor {
class sigma_308_uvc_device final : public hal::uvc_device {
public:
    explicit sigma_308_uvc_device(std::shared_ptr<bsp_308g::uvc_runtime> runtime) : runtime(std::move(runtime)) {}
    ~sigma_308_uvc_device() override;
    int prepare(hal::uvc_event_handler& handler, const std::string& path) override;
    int preparation_status() const override;
    void request_release() override;
    int release() override;
private:
    std::shared_ptr<bsp_308g::uvc_runtime> runtime;
};
class sigma_308_uvc_sink final : public hal::hal_uvc_sink, public sigma_308_endpoint {
public:
    explicit sigma_308_uvc_sink(std::shared_ptr<bsp_308g::uvc_runtime> runtime) : runtime(std::move(runtime)) {}
    ~sigma_308_uvc_sink() override;
    std::int32_t set_config(const hal::uvc_stream_config& config) override;
    std::int8_t init() override;
    std::int8_t deinit() override;
    std::int8_t start() override;
    std::int8_t stop() override;
    std::int8_t start_with(sigma_308_element_control&) override { return start(); }
    std::int8_t stop_with(sigma_308_element_control&) override { return stop(); }
    bool get_input_endpoint(std::uint32_t port, bsp_308g::input_endpoint& endpoint) const override;
private:
    std::shared_ptr<bsp_308g::uvc_runtime> runtime;
    std::shared_ptr<bsp_308g::uvc_stream_sink> sink;
    hal::uvc_stream_config config;
    bool configured = false, active = false;
};
}
#endif

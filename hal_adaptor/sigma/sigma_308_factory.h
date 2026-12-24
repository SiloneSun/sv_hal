#ifndef SIGMA_308_FACTORY_H
#define SIGMA_308_FACTORY_H

#include "hal/hal_node_factory.h"

namespace bsp_308g { class uvc_runtime; class uac_runtime; }

namespace hal_adaptor {

class sigma_308_factory : public hal::node_factory, private hal::orientation_test_control {
public:
    hal::orientation_test_control* get_orientation_test_control() override { return this; }
    int set_test_enabled(bool enabled) override;
    int set_test_rotation(hal::display_rotation rotation) override;
    std::unique_ptr<hal::pipeline_backend> create_pipeline_backend() override;
    std::unique_ptr<hal::gimbal_hal> create_gimbal() override;
#ifdef SV_HAL_ENABLE_UVC
    std::unique_ptr<hal::uvc_device> create_uvc(hal::node_id id) override;
#endif
#ifdef SV_HAL_ENABLE_UAC
    std::unique_ptr<hal::uac_device> create_uac() override;
#endif
    sigma_308_factory();
    ~sigma_308_factory() override;
    std::int32_t query_node_support(hal::HW_TYPE type, hal::node_id id) const override;

private:
#ifdef SV_HAL_ENABLE_UAC
    std::shared_ptr<bsp_308g::uac_runtime> audio_runtime;
    bool uac_device_created = false;
#endif
#ifdef SV_HAL_ENABLE_UVC
    std::shared_ptr<bsp_308g::uvc_runtime> uvc_runtime;
    bool uvc_device_created = false;
#endif
protected:
    hal::node_creation_result create_node(hal::HW_TYPE type, hal::node_id id) override;
};

}
#endif

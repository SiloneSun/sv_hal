#ifndef SIGMA_308_FACTORY_H
#define SIGMA_308_FACTORY_H

#include "hal/hal_node_factory.h"

namespace hal_adaptor {

class sigma_308_factory : public hal::node_factory, private hal::orientation_test_control {
public:
    hal::orientation_test_control* get_orientation_test_control() override { return this; }
    int set_test_enabled(bool enabled) override;
    int set_test_rotation(hal::display_rotation rotation) override;
    std::unique_ptr<hal::pipeline_backend> create_pipeline_backend() override;
    std::unique_ptr<hal::gimbal_hal> create_gimbal() override;
    sigma_308_factory();
    ~sigma_308_factory() override;
    std::int32_t query_node_support(hal::HW_TYPE type, hal::node_id id) const override;

protected:
    hal::node_creation_result create_node(hal::HW_TYPE type, hal::node_id id) override;
};

}
#endif

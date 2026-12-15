#ifndef SIGMA_308_FACTORY_H
#define SIGMA_308_FACTORY_H

#include "hal/hal_node_factory.h"

namespace hal_adaptor {

class sigma_308_factory : public hal::node_factory {
public:
    std::unique_ptr<hal::pipeline_backend> create_pipeline_backend() override;
    sigma_308_factory();
    ~sigma_308_factory() override;
    std::int32_t query_node_support(hal::HW_TYPE type, hal::node_id id) const override;

protected:
    hal::node_creation_result create_node(hal::HW_TYPE type, hal::node_id id) override;
};

}
#endif

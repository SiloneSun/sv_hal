#ifndef HISI_FACTORY_H
#define HISI_FACTORY_H

#include "hal/hal_node_factory.h"

namespace hal_adaptor {

class hisi_factory : public hal::node_factory {
public:
    hisi_factory();
    ~hisi_factory() override;
    std::int32_t query_node_support(hal::HW_TYPE type, hal::node_id id) const override;

protected:
    hal::node_creation_result create_node(hal::HW_TYPE type, hal::node_id id) override;
};

}
#endif

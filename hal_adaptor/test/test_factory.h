#ifndef TEST_FACTORY_H
#define TEST_FACTORY_H

#include "hal/hal_node_factory.h"

namespace hal_adaptor {

class test_factory : public hal::node_factory {
public:
    test_factory();
    ~test_factory() override;
    std::int32_t query_node_support(hal::HW_TYPE type, hal::node_id id) const override;

protected:
    hal::node_creation_result create_node(hal::HW_TYPE type, hal::node_id id) override;
};

}
#endif

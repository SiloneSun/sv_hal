#pragma once
#include "hal_base_node.h"
#include <string>
namespace hal {
class hal_scl : public node {
public:
    ~hal_scl() override = default;
    virtual std::int32_t set_output_size(std::uint32_t width, std::uint32_t height) = 0;
protected:
    hal_scl() : node(1, 1) {}
};
}

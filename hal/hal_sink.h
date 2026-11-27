#pragma once
#include "hal_base_node.h"
#include <string>
namespace hal {
class hal_sink : public node {
public:
    ~hal_sink() override = default;
protected:
    hal_sink() : node(1, 0) {}
};
}

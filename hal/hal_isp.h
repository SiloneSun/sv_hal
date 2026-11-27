#pragma once
#include "hal_base_node.h"
#include <string>
namespace hal {
class hal_isp : public node {
public:
    ~hal_isp() override = default;
protected:
    hal_isp() : node(1, 1) {}
};
}

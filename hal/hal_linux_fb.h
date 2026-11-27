#pragma once
#include "hal_sink.h"
#include <string>
namespace hal {
class hal_linux_fb : public hal_sink {
public:
    ~hal_linux_fb() override = default;
    virtual std::int32_t set_device(const std::string& path) = 0;
protected:
    hal_linux_fb() : hal_sink() {}
};
}

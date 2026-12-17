#ifndef APP_GIMBAL_TYPES_H
#define APP_GIMBAL_TYPES_H
#include "hal/hal_gimbal.h"
#include <cstdint>
namespace sx_app {
struct gimbal_timing { unsigned update_ms{100}, input_timeout_ms{500}; };
struct gimbal_submission { int status{hal::CONTROL_INVALID_STATE}; std::uint64_t id{0}; };
struct gimbal_snapshot {
    bool supported{false}, accepting{false}, busy{false}, owned{false};
    bool stop_unconfirmed{false};
    std::uint64_t completed_id{0}, cancelled_id{0};
    int last_status{0}, completed_status{0};
    hal::gimbal_status device;
    hal::gimbal_capabilities capabilities;
    gimbal_timing timing;
};
}
#endif

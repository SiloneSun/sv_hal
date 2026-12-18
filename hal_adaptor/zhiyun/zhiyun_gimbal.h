#ifndef HAL_ADAPTOR_ZHIYUN_GIMBAL_H
#define HAL_ADAPTOR_ZHIYUN_GIMBAL_H
#include "hal/hal_gimbal.h"
#include "bsp/308g/gimbal/zhiyun_serial.h"
#include <mutex>
#include <string>
namespace hal_adaptor {
class zhiyun_gimbal final : public hal::gimbal_hal {
public:
    explicit zhiyun_gimbal(std::string device = "/dev/ttyS2", unsigned timeout_ms = 100);
    ~zhiyun_gimbal() override;
    hal::gimbal_capabilities capabilities() const override;
    hal::gimbal_status status() const override;
    int initialize() override;
    int refresh_status() override;
    int deinitialize() override;
    int enable_motors(bool enabled) override;
    int set_velocity(const hal::gimbal_velocity& speed) override;
    int stop_motion() override;
    int recenter() override;
    int turn_back() override;
private:
    int exchange(std::uint16_t command, std::uint16_t parameter, std::uint16_t& reply);
    int stop_locked();
    int change_heading_locked(std::uint16_t parameter); // 调用者持有mutex。
    mutable std::mutex mutex;
    std::string path;
    unsigned timeout;
    bsp_308g::zhiyun::serial_port serial;
    hal::gimbal_status state;
};
}
#endif

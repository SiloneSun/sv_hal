#ifndef APP_GIMBAL_CONTROL_H
#define APP_GIMBAL_CONTROL_H
#include "gimbal_types.h"
#include <cstdint>
namespace sx_app {
enum class gimbal_operation { initialize, release, enable, disable, recenter, stop, refresh, turn_back };
// App内部云台业务边界；Web/HID/IPC应通过application_control提交App命令。
class gimbal_control {
public:
    virtual ~gimbal_control() = default;
    virtual gimbal_submission submit(gimbal_operation operation) = 0;
    // 非零控制凭据仅归申请方；其他前端不能续期。停止可以撤销任何持有方。
    virtual std::uint64_t acquire() = 0;
    virtual int input(std::uint64_t token, std::uint64_t sequence,
                      const hal::gimbal_velocity& axes, float speed) = 0;
    // 仅取消指定控制凭据；迟到的松手不能停止新一轮操作。
    virtual void relinquish(std::uint64_t token) = 0;
    virtual gimbal_snapshot snapshot() const = 0;
};
}
#endif

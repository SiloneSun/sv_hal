#ifndef HAL_GIMBAL_H
#define HAL_GIMBAL_H
#include "hal_status.h"
namespace hal {
// 独立设备能力，不继承视频node，不加入pipeline。
struct gimbal_velocity { float yaw{0}, pitch{0}, roll{0}; };
struct gimbal_capabilities {
    float minimum_speed{0.1f}; // 归一化绝对值；更小输入按停止处理。
    bool yaw{true}, pitch{true}, roll{true}, recenter{true};
    bool turn_back{false}; // 前后朝向切换；未实现的平台默认不支持。
};
struct gimbal_status {
    bool initialized{false};
    bool link_fault{false};
    bool motors_known{false};
    bool motors_enabled{false};
    bool stop_acknowledged{false}; // 仅协议应答，不表示机械已静止。
    bool device_fault{false};
    int last_status{CONTROL_OK};
};
class gimbal_hal {
public:
    virtual ~gimbal_hal() = default;
    virtual gimbal_capabilities capabilities() const = 0;
    virtual gimbal_status status() const = 0;
    virtual int refresh_status() { return CONTROL_UNSUPPORTED; }
    virtual int initialize() = 0; // 只初始化通信，不开电机、不操作物理供电。
    virtual int deinitialize() = 0; // 释放通信，不自动折叠。
    virtual int enable_motors(bool enabled) = 0;
    // [-1,1]；正负由适配层映射到设备轴方向，不表示度/秒。
    virtual int set_velocity(const gimbal_velocity& speed) = 0;
    virtual int stop_motion() = 0;
    virtual int turn_back() { return CONTROL_UNSUPPORTED; } // 应答不表示机械动作已完成。
    virtual int recenter() = 0; // 成功仅表示回中命令已收到应答。
};
}
#endif

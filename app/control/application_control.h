#ifndef SX_APP_APPLICATION_CONTROL_H
#define SX_APP_APPLICATION_CONTROL_H
#include "camera_control.h"
#include "app/audio/uac_control.h"
#include "app/testing/test_control.h"
#include "app/gimbal/gimbal_types.h"
namespace sx_app {
// 协议无关的App命令数据；传输层只做HTTP/HID/IPC编码转换，不获取设备接口。
struct start_test_command { test_config config; };
struct stop_test_command { std::uint64_t id{0}; };
enum class app_gimbal_operation { initialize, release, enable, disable, recenter, stop, refresh, acquire, input, relinquish, turn_back };
struct gimbal_command {
    app_gimbal_operation operation{app_gimbal_operation::stop};
    std::uint64_t token{0}, sequence{0};
    float yaw{0}, pitch{0}, roll{0}, speed{0}; // [-1,1]轴输入、[0,1]速度比例。
};
struct gimbal_command_reply {
    int status{hal::CONTROL_INVALID_STATE};
    std::uint64_t id{0}; // 离散操作已接收；用gimbal_status查询完成状态。
    std::uint64_t token{0}; // acquire成功时私下返回，不发布到公共状态。
};
// 唯一的前端控制入口。submit只接收业务请求，不等待相机硬件/云台串口。
// 各模块请求号分别编号；异步相机结果和云台最近结果不能混用。
// 生命周期由main保证，前端须先停止并结束所有回调，App才能close/析构。
class application_control {
public:
    virtual ~application_control() = default;
    virtual uac_submission submit(const uac_command&) { return {}; }
    virtual std::optional<uac_result> query_uac_command_result(std::uint64_t) const { return {}; }
    virtual uac_snapshot query_uac_status() const { return {}; }
    virtual submission submit(const camera_command& command) = 0;
    virtual test_submission submit(const start_test_command& command) = 0;
    virtual bool submit(const stop_test_command& command) = 0;
    virtual gimbal_command_reply submit(const gimbal_command& command) = 0;
    virtual std::optional<camera_result> query_camera_command_result(std::uint64_t id) const = 0;
    virtual camera_control_snapshot query_camera_status() const = 0;
    virtual std::optional<test_snapshot> query_test_status() const = 0; // 无测试服务返回空。
    virtual gimbal_snapshot query_gimbal_status() const = 0;
};
}
#endif

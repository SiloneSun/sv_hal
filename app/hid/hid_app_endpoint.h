#ifndef SX_APP_HID_APP_ENDPOINT_H
#define SX_APP_HID_APP_ENDPOINT_H
#include "app/control/application_control.h"
#include "hid_protocol.h"
#include <deque>
struct cJSON;
namespace sx_app::snh {
// 单个HID收发线程持有；协议只调用App命令接口，不获取camera/gimbal/HAL对象。
// seed由服务从系统随机源提供；hello建立新会话，设备重启/重连不会复用旧命令号。
class app_endpoint {
public:
    app_endpoint(application_control& app, std::uint32_t seed);
    ~app_endpoint();
    app_endpoint(const app_endpoint&) = delete;
    app_endpoint& operator=(const app_endpoint&) = delete;
    std::optional<message> handle(const message& request);
    void reset(); // 断连/停止时归还本会话摇杆控制权，不操作其他前端的凭据。
private:
    std::string hello(const cJSON* request);
    std::string status();
    std::string camera(const cJSON* request);
    std::string camera_result(const cJSON* request);
    std::string gimbal(const cJSON* request);
    void release_lease();
    struct record { std::uint32_t id; std::uint16_t command; std::string body, reply; };
    application_control& app;
    std::uint32_t session_seed, session{0}, high_water{0};
    bool established{false};
    std::uint64_t owned_token{0};
    std::deque<std::uint64_t> camera_requests; // 仅本协议会话提交的相机请求号。
    std::deque<record> records; // 最近64条；旧编号即使被回收也不能再次执行。
};
}
#endif

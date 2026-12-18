#ifndef SX_APP_HID_SERVICE_H
#define SX_APP_HID_SERVICE_H
#include "app/control/application_control.h"
#include "hid_channel.h"
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
namespace sx_app {
struct hid_config { std::string device{"/dev/hidg0"}; };
// 可选协议前端，与Web并列，只借用App命令接口。App必须覆盖本对象寿命。
// 独立收发线程等待HID节点；启动不切换USB模式、不启动UVC、不控制物理供电。
// main串行调用start/stop；退出先stop全部协议前端，再关闭App和相机。
class hid_service {
public:
    explicit hid_service(application_control& app, std::unique_ptr<snh::hid_channel> channel = snh::make_posix_hid_channel());
    ~hid_service();
    hid_service(const hid_service&) = delete;
    hid_service& operator=(const hid_service&) = delete;
    bool start(const hid_config& config = {});
    void stop();
    bool running() const { return active.load(); } // 服务线程存活，不等于USB已连接或握手成功。
private:
    void run();
    void wait_retry();
    application_control& app;
    std::unique_ptr<snh::hid_channel> channel;
    hid_config config;
    std::atomic<bool> stopping{true}, active{false};
    std::thread worker;
    std::mutex retry_mutex;
    std::condition_variable retry;
};
}
#endif

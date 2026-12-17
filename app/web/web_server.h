#ifndef SX_APP_WEB_SERVER_H
#define SX_APP_WEB_SERVER_H

#include "app/control/camera_control.h"
#include <memory>
#include <string>

namespace sx_app {
class test_control;
struct web_config {
    std::string bind_address{"0.0.0.0"};
    int port{8080}; // 0仅用于测试时由系统分配空闲端口。
};

// 生命周期由main串行控制；stop等待HTTP回调/线程退出后返回。
// 仅借用协议无关的camera_control，不拥有camera，不访问pipeline/BSP。
// control必须覆盖Web寿命；先stop Web，再close controller并清理相机。
class web_server {
public:
    explicit web_server(camera_control& control, test_control* tests = nullptr);
    ~web_server();
    web_server(const web_server&) = delete;
    web_server& operator=(const web_server&) = delete;
    bool start(const web_config& config = {});
    void stop();
    bool running() const;
    int port() const;
private:
    class implementation;
    camera_control& m_control;
    test_control* m_tests; // 可选、借用；寿命须覆盖Web。
    std::unique_ptr<implementation> m_impl;
};
}
#endif

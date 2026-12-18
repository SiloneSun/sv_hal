#ifndef SX_APP_WEB_SERVER_H
#define SX_APP_WEB_SERVER_H

#include "app/control/application_control.h"
#include <memory>
#include <string>

namespace sx_app {
struct web_config {
    std::string bind_address{"0.0.0.0"};
    int port{8080}; // 0仅用于测试时由系统分配空闲端口。
};

// 生命周期由main串行控制；stop等待HTTP回调/线程退出后返回。
// 只借用App命令入口，不持有camera/gimbal/test控制接口，不访问设备和BSP。
// App必须覆盖Web寿命；先stop Web，再close App并按原顺序清理相机。
class web_server {
public:
    explicit web_server(application_control& application);
    ~web_server();
    web_server(const web_server&) = delete;
    web_server& operator=(const web_server&) = delete;
    bool start(const web_config& config = {});
    void stop();
    bool running() const;
    int port() const;
private:
    class implementation;
    application_control& m_application; // 借用；App寿命覆盖Web。
    std::unique_ptr<implementation> m_impl;
};
}
#endif

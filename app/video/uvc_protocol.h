#ifndef SX_APP_UVC_PROTOCOL_H
#define SX_APP_UVC_PROTOCOL_H
#include "hal/hal_uvc.h"
#include <chrono>
#include <memory>
namespace sx_app {
class application_control;
// 服务内部USB回调/等待接口；仅控制生命周期，不向外公开HAL事件handler。
class uvc_protocol {
public:
    virtual ~uvc_protocol() = default;
    virtual int prepareUvc(const std::string& path = {}) = 0;
    virtual int preparation_status() const = 0;
    virtual void beginReleaseUvc() = 0;
    virtual int releaseUvc() = 0;
    // 退出兜底：不访问App，唤醒并等待所有平台回调退出。
    virtual int abort() = 0;
    virtual void tick() = 0;
    virtual void wait_for_work(std::chrono::milliseconds interval) = 0;
    virtual bool settled() const = 0;
    virtual int cleanup_status() const = 0;
};
using uvc_protocol_creator = std::unique_ptr<uvc_protocol> (*)(application_control&, std::unique_ptr<hal::uvc_device>);
}
#endif

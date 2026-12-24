#ifndef SX_APP_VIDEO_UVC_SERVICE_H
#define SX_APP_VIDEO_UVC_SERVICE_H
#include "uvc_stream_session.h"
#include "uvc_protocol.h"
namespace sx_app {
// App独立持有的UVC业务服务：媒体部分始终存在，USB协议按构建配置可选。
// 不拥有camera/coordinator/application；媒体操作限原App控制线程。
class uvc_service {
public:
    uvc_service(hal::node_factory& factory, hal::pipeline& pipeline,
        std::unique_ptr<hal::uvc_device> device = {}, uvc_protocol_creator creator = nullptr);
    ~uvc_service();
    uvc_service(const uvc_service&) = delete;
    uvc_service& operator=(const uvc_service&) = delete;
    // App队列构造完成后再准备USB框架；不预选规格、不申请媒体链路。
    int prepareUvc(application_control& application, const std::string& path = {});
    int preparation_status() const;
    void beginReleaseUvc();
    int releaseUvc();
    int abortProtocol(); // 在application销毁前唤醒/等待回调；不等待媒体命令排空。
    void tick();
    void wait_for_work(std::chrono::milliseconds interval);
    bool settled() const;
    int cleanup_status() const;
    // 以下只控制媒体，跨业务接管/恢复由App协调模块串行调用。
    int resolveStream(const hal::uvc_stream_config& config, hal::uvc_stream_preparation& context);
    int prepareStream(hal::uvc_stream_preparation&& context);
    int startStream();
    int releaseStreamResources();
    int requestKeyframe();
    void selectStream(const hal::uvc_stream_config& config);
    void completeStreamRelease();
    uvc_media_status streamStatus() const;
    bool streamSelected() const;
    bool streamFailed() const;
    hal::uvc_stream_config streamConfig() const;
private:
    uvc_stream_session m_stream;
    std::unique_ptr<hal::uvc_device> m_device;
    uvc_protocol_creator m_creator;
    application_control* m_application = nullptr; // 仅校验绑定身份；析构不解引用。
    std::unique_ptr<uvc_protocol> m_protocol;
};
// 必须声明在application之后、UVC服务之前析构；异常退出也先结束USB回调。
class uvc_protocol_scope {
public:
    explicit uvc_protocol_scope(uvc_service& service) : m_service(service) {}
    ~uvc_protocol_scope();
    uvc_protocol_scope(const uvc_protocol_scope&) = delete;
    uvc_protocol_scope& operator=(const uvc_protocol_scope&) = delete;
    void dismiss() { m_active = false; return; }
private:
    uvc_service& m_service;
    bool m_active = true;
};
}
#endif

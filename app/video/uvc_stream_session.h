#ifndef SX_APP_UVC_STREAM_SESSION_H
#define SX_APP_UVC_STREAM_SESSION_H
#include "hal/hal_pipeline.h"
#include <optional>
namespace sx_app {
struct uvc_media_status {
    bool resources_ready = false;
    bool running = false;
    bool resources_present = false;
    bool runtime_active = false;
    bool cleanup_required = false;
    int cleanup_status = hal::CONTROL_OK;
    std::optional<hal::uvc_stream_config> config;
};
// uvc_service内部的单次媒体生命周期组件。
// 不注册USB回调、不控制camera、不创建线程，所有调用限App控制线程。
// factory/pipeline覆盖本对象寿命；析构不代替显式清理，pipeline保留失败申请。
class uvc_stream_session {
public:
    uvc_stream_session(hal::node_factory& factory, hal::pipeline& pipeline);
    uvc_stream_session(const uvc_stream_session&) = delete;
    uvc_stream_session& operator=(const uvc_stream_session&) = delete;
    int resolve(const hal::uvc_stream_config& config, hal::uvc_stream_preparation& context);
    int prepare(hal::uvc_stream_preparation&& context);
    int start();
    // 只撤回媒体feature。跨业务恢复完成后由coordinator在原位置清除逻辑缓存。
    int release_resources();
    int request_keyframe();
    uvc_media_status status() const;
    // 与原camera字段保持同一事务时点；不等同于feature实际prepared/running。
    void select(const hal::uvc_stream_config& config);
    void complete_release();
    bool selected() const { return m_ready; }
    bool failed() const { return m_failed; }
    hal::uvc_stream_config selected_config() const { return m_config; }
private:
    hal::node_factory& m_factory;
    hal::pipeline& m_pipeline;
    bool m_ready = false;
    bool m_failed = false;
    hal::uvc_stream_config m_config;
};
}
#endif

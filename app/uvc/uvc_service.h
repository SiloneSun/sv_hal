#ifndef SX_APP_UVC_SERVICE_H
#define SX_APP_UVC_SERVICE_H
#include "app/control/application_control.h"
#include "hal/hal_uvc.h"
#include <condition_variable>
#include <mutex>
#include <chrono>
namespace sx_app {
// USB回调只登记目标并等待；tick由相机主线程调用，仅经App提交命令。
class uvc_service final : private hal::uvc_event_handler {
public:
    uvc_service(application_control& app, std::unique_ptr<hal::uvc_device> device);
    ~uvc_service();
    // 不接收视频尺寸；返回OK仅表示平台接收准备请求，prepared状态须查询。
    int prepareUvc(const std::string& path = {});
    int preparation_status() const;
    void beginReleaseUvc(); // 关闭接收并请求平台退出，仍须tick完成在途视频清理。
    int releaseUvc(); // 主线程等settled后调用；不在SDK回调内调用。

    void tick();
    void wait_for_work(std::chrono::milliseconds interval);
    bool settled() const; // 仅表示命令已结束；join仍须反馈清理失败。
    int cleanup_status() const;
private:
    int control(hal::uvc_control_target, hal::uvc_control_query, std::uint8_t*, std::size_t&) override;
    void control_disconnected() override;
    int run_camera_control(const camera_command&, std::optional<hal::exposure_status>&);
    int vendor_control(std::uint8_t* data, std::size_t& length, bool set);
    std::mutex control_mutex;
    std::uint64_t control_session{0}, control_token{0}, control_sequence{0};
    std::uint32_t control_request_id{0};
    std::array<std::uint8_t, 64> last_control_request{}, last_control_reply{};
    int start_stream(const hal::uvc_stream_config& config) override;
    int stop_stream() override;
    void request_keyframe() override;
    int request(const std::optional<hal::uvc_stream_config>& config);
    enum class phase { idle, stop, start, cleanup };
    application_control& app;
    std::unique_ptr<hal::uvc_device> device;
    mutable std::mutex mutex;
    std::condition_variable changed;
    std::mutex callback_mutex;
    bool closing = false, idr_requested = false;
    bool preparation_requested = false; // 平台准备请求已接收；不代表实际prepared。
    std::optional<hal::uvc_stream_config> desired;
    std::uint64_t generation = 0, completed = 0;
    int last_status = 0;
    // 以下仅主线程访问；settled也限主线程调用。
    std::uint64_t processing = 0, request_id = 0;
    phase step = phase::idle;
    int failure = 0;
    int cleanup_error = 0;
};
}
#endif

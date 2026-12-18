#ifndef HAL_UVC_H
#define HAL_UVC_H
#include "hal_venc.h"
#include <string>
#include <cstddef>
namespace hal {
// 协议无关视频规格，不含FourCC、USB实体号或SDK句柄。
struct uvc_stream_config {
    video_codec codec = video_codec::UNKNOWN;
    std::uint32_t width = 0, height = 0, fps_num = 0, fps_den = 1;
};
inline bool same_uvc_config(const uvc_stream_config& a, const uvc_stream_config& b)
{
    return a.codec == b.codec && a.width == b.width && a.height == b.height &&
        a.fps_num && a.fps_den && b.fps_num && b.fps_den &&
        std::uint64_t(a.fps_num) * b.fps_den == std::uint64_t(b.fps_num) * a.fps_den;
}
enum class uvc_control_target { auto_exposure, exposure_time, vendor };
enum class uvc_control_query { current, minimum, maximum, resolution, defaults, info, length, set };
// USB请求只通知App；回调成功表示相机实际操作完成，不只是入队。
class uvc_event_handler {
public:
    virtual ~uvc_event_handler() = default;
    virtual int start_stream(const uvc_stream_config& config) = 0;
    virtual int stop_stream() = 0;
    virtual void request_keyframe() = 0;
    // 有界控制载荷；set仅在完整DATA阶段执行，query由平台映射UVC请求。
    virtual int control(uvc_control_target, uvc_control_query, std::uint8_t*, std::size_t&) { return CONTROL_UNSUPPORTED; }
    virtual void control_disconnected() { return; }
};
class uvc_device {
public:
    virtual ~uvc_device() = default;
    // 空路径由平台发现；App保证handler存活到release返回。
    // 返回OK表示接收准备请求；仅preparation_status()==OK才表示实际prepared。
    virtual int prepare(uvc_event_handler& handler, const std::string& path = {}) = 0;
    // WOULD_BLOCK=准备中，OK=平台资源就绪，其他值为未准备/失败。
    virtual int preparation_status() const = 0;
    virtual void request_release() = 0;
    virtual int release() = 0; // 先request_release并解除上层回调等待，再等待平台退出。
};

// 视频消费者与USB控制服务生命周期独立；平台持有码流缓冲。
// init/connect不出流，stop等待已接收交付结束；deinit前须停止和解绑。
class hal_uvc_sink : public node {
public:
    ~hal_uvc_sink() override = default;
    // init前校验规格与设备身份，不配置USB gadget。
    virtual std::int32_t set_config(const uvc_stream_config& config) = 0;
protected:
    hal_uvc_sink() : node(1, 0) {}
};
}
#endif

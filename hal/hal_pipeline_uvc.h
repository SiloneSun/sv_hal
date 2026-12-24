#ifndef HAL_PIPELINE_UVC_H
#define HAL_PIPELINE_UVC_H
#include "hal_uvc.h"
#include "hal_sensor.h"
#include <memory>
namespace hal {
class pipeline;
struct uvc_stream_preparation_state;
// 仅表示主机已选规格后的媒体链路准备，不是USB框架prepare。
// 同一pipeline/控制线程内单次使用；factory/pipeline须覆盖上下文寿命。
// 不预留资源；prepare消费上下文，失败也不可重放。
class uvc_stream_preparation {
public:
    uvc_stream_preparation();
    ~uvc_stream_preparation();
    uvc_stream_preparation(uvc_stream_preparation&&) noexcept;
    uvc_stream_preparation& operator=(uvc_stream_preparation&&) noexcept;
    uvc_stream_preparation(const uvc_stream_preparation&) = delete;
    uvc_stream_preparation& operator=(const uvc_stream_preparation&) = delete;
    bool valid() const;
    sensor_mode source() const; // 供App协调原预览源，只返回规格，不暴露节点。
private:
    friend class pipeline;
    std::unique_ptr<uvc_stream_preparation_state> m_state;
};
struct uvc_stream_pipeline_result {
    sensor_mode source;
    venc_config encoder;
};
}
#endif

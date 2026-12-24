#ifndef HAL_PIPELINE_RECORDING_H
#define HAL_PIPELINE_RECORDING_H
#include "hal_video_selection.h"
#include <memory>
#include <optional>
namespace hal {
class pipeline;
struct recording_preparation_state;
// 描述视频录制链路需求；不含路径、平台节点、端口或文件命名策略。
struct recording_pipeline_request {
    sensor_mode initial_source;
    venc_config encoder; // selection为空时执行确定配置（保留旧入口/失败恢复语义）。
    std::optional<video_encode_request> selection;
    std::optional<sensor_mode> source_override; // 已有恢复事务指定原源，不按当前屏幕重新选档。
};
// 仅限同一pipeline、同一控制线程内的一次同步准备，不预留资源。
// factory/pipeline寿命须覆盖上下文；prepare消费上下文，失败也不可重用。
class recording_preparation {
public:
    recording_preparation();
    ~recording_preparation();
    recording_preparation(recording_preparation&&) noexcept;
    recording_preparation& operator=(recording_preparation&&) noexcept;
    recording_preparation(const recording_preparation&) = delete;
    recording_preparation& operator=(const recording_preparation&) = delete;
    bool valid() const;
    sensor_mode source() const;
    std::optional<sensor_mode> previous_source() const;
    bool has_display() const;
    int preview_output(scl_output_config& output) const; // 给旧业务协调使用的目标预览几何。
private:
    friend class pipeline;
    std::unique_ptr<recording_preparation_state> m_state;
};
struct recording_pipeline_result {
    sensor_mode source;
    venc_config encoder;
    scl_output_config release_output;
};
}
#endif

#ifndef HAL_PIPELINE_VIDEO_RECONFIGURATION_H
#define HAL_PIPELINE_VIDEO_RECONFIGURATION_H
#include "hal_video_selection.h"
#include <optional>
namespace hal {
// App只声明参与业务及其配置，不构造节点/端口回调。
struct preview_reconfiguration_request {
    scl_output_config output;
    scl_output_config release_output; // 首次prepare之前的基线，不能用本次旧输出替代。
};
struct recording_reconfiguration_request {
    venc_config current;
    std::optional<video_encode_request> selection;
    std::optional<video_encode_request> selection_override;
    std::optional<venc_config> exact_encoder; // 失败恢复的确定配置，不受推荐列表限制。
    std::optional<scl_output_config> exact_output;
    scl_output_config release_output;
};
struct video_reconfiguration_request {
    sensor_mode source;
    std::optional<preview_reconfiguration_request> preview;
    std::optional<recording_reconfiguration_request> recording;
};
struct video_reconfiguration_result {
    int status = CONTROL_INVALID_STATE;
    // 区分能力/计划预检拒绝与已进入原重配事务；App据此保留原自动重试屏障语义。
    bool execution_attempted = false;
    // 只在整组重配成功后提供新的录像编码参数。
    std::optional<venc_config> encoder;
};
}
#endif

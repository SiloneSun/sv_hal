#ifndef SX_APP_CAMERA_STATUS_H
#define SX_APP_CAMERA_STATUS_H

#include "hal/hal_display.h"
#include "hal/hal_sensor.h"
#include "hal/hal_scl.h"
#include "recording_config.h"
#include "hal/hal_uvc.h"
#include "hal/hal_av_recorder.h"
#include <optional>
#include <string>

namespace sx_app {
// camera业务状态；设备信息查询失败时单独返回查询状态，不伪造零尺寸。
struct camera_status {
    bool board_recording_supported = false;
    hal::av_recording_status board_recording;
    bool orientation_test_supported{false}; // controller合并可选平台测试能力，不由camera操作BSP。
    std::optional<hal::display_rotation> test_rotation;
    bool uvc_stream_resources_ready{false}; // 仅本次视频链路，不表示USB服务prepared。
    bool uvc_running{false};
    bool uvc_resources_present{false};
    bool uvc_runtime_active{false};
    bool uvc_cleanup_required{false};
    bool uvc_restore_pending{false};
    int uvc_cleanup_status{0};
    std::optional<hal::uvc_stream_config> uvc;
    bool preview_prepared{false};
    bool preview_running{false};
    bool recording_prepared{false};
    bool recording_running{false};
    bool recording_failed{false};
    bool recording_file_created{false}; // 由sink确认已排他创建，不以设置路径推断。
    std::uint64_t recording_sequence{0}; // 每次设置新录像路径成功后递增，用于区分同名重录。
    std::string recording_path; // 最近一次实际设置的文件路径；不表示完整录制成功。
    bool source_restore_pending{false};
    bool preview_preparation_restore_pending{false};
    bool preview_resources_present{false};
    bool recording_resources_present{false};
    bool preview_runtime_active{false};
    bool recording_runtime_active{false};
    bool preview_cleanup_required{false};
    bool recording_cleanup_required{false};
    bool preview_recovery_available{false}; // 表示满足恢复接口的基础条件，不保证恢复成功。
    int preview_cleanup_status{0};
    int recording_cleanup_status{0};
    int reconfiguration_status{0};
    int automatic_reconfiguration_status{0};
    int sensor_query_status{hal::CONTROL_INVALID_STATE};
    int preview_query_status{hal::CONTROL_INVALID_STATE};
    std::optional<hal::sensor_mode> sensor;
    std::optional<hal::scl_output_config> preview_output;
    std::optional<recording_config> recording;
};
}
#endif

#ifndef SX_APP_CAMERA_H
#define SX_APP_CAMERA_H

#include <memory>
#include <string>
#include "hal/hal_pipeline.h"
#include "hal/hardware_type.h"
#include "recording_config.h"
#include "hal/hal_sensor.h"
#include "hal/hal_scl.h"

namespace hal {
class node_factory;
}

namespace sx_app {

// 控制接口由调用方串行执行；业务只依赖 HAL，不识别具体平台节点。
class camera {
public:
    explicit camera(hal::node_factory& factory);
    ~camera();
    camera(const camera&) = delete;
    camera& operator=(const camera&) = delete;
    int init();
    int deinit();
    int start();
    int stop();

    // 功能生命周期：准备不出流；停止保留资源，可再次启动。
    int preparePreview();
    int startPreview();
    int stopPreview();
    int releasePreview();

    // 录像四阶段；app 控制接口串行调用，资源与预览共用 pipeline。
    int prepareRecording(const recording_config& config);
    // 选择 /sdcard（目录存在时），否则 /tmp，生成本次文件名。
    int startRecording();
    // 停止录制并完成文件收尾，保留资源供下一次 start。
    int stopRecording();
    int releaseRecording();

private:
    // 固定业务步骤使用具名函数，便于追查调用关系、设置断点及增加日志。
    std::int8_t preparePreviewResources(hal::pipeline::resource_request& request);
    std::int8_t acquireCameraNode(hal::pipeline::resource_request& request,
                                 hal::HW_TYPE type, const char* name);

    int ensurePipeline();
    std::int8_t prepareRecordingResources(hal::pipeline::resource_request& request);
    std::shared_ptr<hal::node> createRecordingEncoder();
    int configureRecordingOutput(hal::pipeline::resource_request& request);
    std::int8_t applyRecordingOutput(const std::shared_ptr<hal::hal_scl>& scl,
                                    const hal::scl_output_config& config);
    static std::int8_t restoreRecordingOutput(const std::shared_ptr<hal::hal_scl>& scl,
                                              const hal::scl_output_config& config);
    int validateRecordingOutput(const std::shared_ptr<hal::hal_scl>& scl) const;
    int buildRecordingPath(std::string& path) const;

    std::int8_t acquireCameraSensor(hal::pipeline::resource_request& request,
                                     const hal::sensor_mode& target);
    std::shared_ptr<hal::node> createCameraSensor(const hal::sensor_mode& target);

    // 外部提供并持有工厂，其生命周期必须覆盖 camera。
    hal::node_factory& m_factory;
    // 相机各功能共用；预览仅持有自己的资源、运行申请。
    std::unique_ptr<hal::pipeline> m_pipeline;
    bool m_preview_prepared = false;
    recording_config m_recording_config;
    bool m_recording_prepared = false;
    bool m_recording_running = false;
    bool m_recording_failed = false;
};

}
#endif

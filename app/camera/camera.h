#ifndef SX_APP_CAMERA_H
#define SX_APP_CAMERA_H

#include <memory>
#include <string>
#include <optional>
#include "hal/hal_pipeline.h"
#include "hal/hardware_type.h"
#include "recording_config.h"
#include "camera_status.h"
#include "hal/hal_sensor.h"
#include "hal/hal_scl.h"
#include "hal/hal_display.h"
#include "hal/hal_uvc.h"
#include "hal/hal_isp.h"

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
    // 只在相机控制线程查询；其他线程通过controller快照访问。
    camera_status getStatus() const;
    int init();
    int deinit();
    int start();
    int stop();

    // 功能生命周期：准备不出流；停止保留资源，可再次启动。
    int preparePreview();
    int startPreview();
    int stopPreview();
    int releasePreview();
    // 调用方与其他 camera 控制接口串行调用；按显示建议重建预览专属资源。
    // 不支持后不再读取，直到预览重新准备；暂时失败可在后续调用中重试。
    // 重配失败恢复旧配置并暂停自动调整；可显式重试恢复。
    int pollDisplayRotation();
    int retryPreviewReconfiguration();

    // 录像四阶段；app 控制接口串行调用，资源与预览共用 pipeline。
    int prepareRecording(const recording_config& config);
    // 新请求入口：prepare 协调源方向并选择规格，start 不再选择。
    int prepareRecording(const recording_request& request);
    int getRecordingSelection(resolved_recording_config& selection) const;
    // 控制线程调用；只查询已准备且健康的录像链路，不创建/初始化节点。
    // 未准备返回INVALID_STATE，方向待协调返回WOULD_BLOCK；失败保持输出。
    // 运行中按已锁定的Sensor模式查询，不按新屏幕方向改变源或编码配置。
    int queryRecordingCapabilities(const recording_capability_query& query,
                                   recording_capabilities& capabilities) const;
    // 选择 /sdcard（目录存在时），否则 /tmp，生成本次文件名。
    int startRecording();
    // 停止录制并完成文件收尾，保留资源供下一次 start。
    int stopRecording();
    int releaseRecording();
    // UVC服务prepare不在此申请视频资源。主机给出规格后串行调用此入口。
    // 可接管未运行录像预热；本次链路申请与启动均成功才报告成功。
    int startUvc(const hal::uvc_stream_config& config);
    // 停流、撤回本次视频资源并恢复屏幕方向；USB服务继续prepared。
    int stopUvc();
    int requestUvcKeyframe();
    // 供App命令执行器调用；不创建ISP，不改变视频生命周期。
    int queryExposure(hal::exposure_status& value) const;
    int setAutoExposure(bool automatic);
    int setExposureTime(std::uint32_t us);


private:
    bool uvcOwnsResources() const;
    int prepareUvcStream(const hal::uvc_stream_config& config);
    int startUvcStream();
    int releaseUvcStream();
    int selectUvcConfiguration(const hal::uvc_stream_config& config,
                               hal::sensor_mode& mode, hal::venc_config& encoder) const;
    int restoreUvcPreparation();
    int restoreUvcPreview();
    std::int8_t prepareUvcResources(hal::pipeline::resource_request& resources,
                                    const hal::sensor_mode& target);
    hal::node_creation_result createUvcEncoder();
    hal::node_creation_result createUvcSink();
    // 固定业务步骤使用具名函数，便于追查调用关系、设置断点及增加日志。
    std::int8_t preparePreviewResources(hal::pipeline::resource_request& request,
        const hal::sensor_mode& target, const std::shared_ptr<hal::hal_display>& display,
        const std::optional<hal::display_rotation>& rotation);
    int selectPreviewPreparation(hal::sensor_mode& target, std::shared_ptr<hal::hal_display>& display,
        std::optional<hal::display_rotation>& rotation);
    int coordinatePreviewPreparation(const hal::sensor_mode& target);
    int restorePreviewPreparation();
    int reconfigureRecordingSource(const hal::sensor_mode& target, const recording_request* request,
        const recording_config* exact_config = nullptr, const hal::scl_output_config* exact_output = nullptr);
    std::int8_t acquireCameraNode(hal::pipeline::resource_request& request,
                                 hal::HW_TYPE type, hal::node_id id);

    int ensurePipeline();
    void resetDisplayRotationQuery();
    int buildPreviewOutputConfig(const hal::hal_display& display,
                                 const hal::sensor_mode& source,
                                 hal::scl_output_config& config) const;
    int selectPreviewSensorMode(hal::display_rotation rotation, hal::sensor_mode& selected) const;
    int reconfigurePreview(const hal::scl_output_config& config, const hal::sensor_mode& mode);
    int appendRecordingReconfiguration(const hal::sensor_mode& mode,
                                        hal::pipeline::reconfiguration_plan& plan,
                                        recording_config& selected,
                                        const recording_request* request_override = nullptr,
                                        const recording_config* exact_config = nullptr,
                                        const hal::scl_output_config* exact_output = nullptr);
    static std::int8_t reconfigureRecordingEncoder(const std::shared_ptr<hal::hal_venc>& encoder,
                                                   const hal::venc_config& config);
    static std::int8_t applyRecordingSclOutput(const std::shared_ptr<hal::hal_scl>& scl,
                                               const hal::sensor_mode& source,
                                               const hal::venc_config& config);
    static std::int8_t configurePreviewSource(const std::shared_ptr<hal::hal_sensor>& sensor,
                                             const std::shared_ptr<hal::node>& isp,
                                             const hal::sensor_mode& mode);
    static std::int8_t applyPreviewOutput(const std::shared_ptr<hal::hal_scl>& scl,
                                         const hal::sensor_mode& source,
                                         const hal::scl_output_config& config);
    std::int8_t prepareRecordingResources(hal::pipeline::resource_request& request,
                                        const recording_request* selection_request = nullptr,
                                        const hal::sensor_mode* source_target = nullptr);
    int prepareRecordingSource(const recording_request& request, hal::sensor_mode& target);
    int restoreRecordingPreparation();
    int resolveRecordingRequest(const recording_request& request, recording_config& config);
    hal::node_creation_result createRecordingEncoder();
    int configureRecordingOutput(hal::pipeline::resource_request& request);
    int configurePreviewOutput(hal::pipeline::resource_request& request);
    static std::string makeSclOutputConfigKey(hal::node_id id, std::uint32_t port);
    int configureSclOutputPort(hal::pipeline::resource_request& request, hal::node_id id,
                              std::uint32_t port,
                              const hal::scl_output_config& config);
    static std::int8_t applySclOutputPortConfig(const std::shared_ptr<hal::hal_scl>& scl,
                                        std::uint32_t port, const hal::scl_output_config& config);
    std::int8_t restoreSclOutputPortConfig(const std::shared_ptr<hal::hal_scl>& scl,
                                          hal::node_id id, std::uint32_t port, const hal::scl_output_config& config);
    int validateRecordingOutput(const std::shared_ptr<hal::hal_scl>& scl) const;
    int buildRecordingPath(std::string& path) const;

    std::int8_t acquireCameraSensor(hal::pipeline::resource_request& request,
                                     const hal::sensor_mode& target);
    hal::node_creation_result createCameraSensor(const hal::sensor_mode& target);

    // 外部提供并持有工厂，其生命周期必须覆盖 camera。
    hal::node_factory& m_factory;
    // 相机各功能共用；预览仅持有自己的资源、运行申请。
    std::unique_ptr<hal::pipeline> m_pipeline;
    bool m_uvc_stream_resources_ready = false;
    bool m_uvc_failed = false;
    hal::uvc_stream_config m_uvc_config;
    hal::venc_config m_uvc_encoder;
    struct uvc_preparation_snapshot {
        std::optional<hal::sensor_mode> mode;
        hal::scl_output_config preview;
        recording_config recording;
        std::optional<recording_request> request;
        std::optional<hal::scl_output_config> recording_output;
        bool had_recording = false;
        bool recording_released = false;
        bool source_changed = false;
    };
    // 仅失败回退期间保留；成功prepare后丢弃旧录像意图。
    std::optional<uvc_preparation_snapshot> m_uvc_preparation_snapshot;
    bool m_uvc_preview_restore_pending = false;
    std::optional<uvc_preparation_snapshot> m_uvc_preview_baseline;
    bool m_preview_prepared = false;
    bool m_preview_running = false;
    static constexpr std::uint32_t kPreviewPortraitWidth = 170;
    static constexpr std::uint32_t kPreviewPortraitHeight = 304;
    hal::scl_output_config m_preview_output{true, {}, kPreviewPortraitWidth, kPreviewPortraitHeight};
    std::optional<hal::scl_output_config> m_preview_release_config;
    int m_preview_reconfiguration_error = hal::CONTROL_OK;
    bool m_display_rotation_unsupported = false;
    bool m_display_rotation_known = false;
    hal::display_rotation m_display_rotation = hal::display_rotation::ROTATION_0;
    std::int32_t m_display_rotation_query_status = hal::CONTROL_OK;
    recording_config m_recording_config;
    std::optional<recording_request> m_recording_request;
    std::optional<hal::scl_output_config> m_recording_release_config;
    bool m_recording_prepared = false;
    bool m_recording_running = false;
    bool m_recording_failed = false;
    std::string m_recording_path;
    std::uint64_t m_recording_sequence{0};
    struct preparation_snapshot {
        hal::sensor_mode mode;
        hal::scl_output_config preview;
    };
    // 首次录像准备改变预览源后，后续失败时恢复；清理失败保留到显式重试。
    std::optional<preparation_snapshot> m_recording_preparation_snapshot;
    struct preview_preparation_snapshot {
        hal::sensor_mode mode;
        recording_config config;
        std::optional<recording_request> request;
        hal::scl_output_config output;
        bool source_changed = false;
    };
    // 未准备预览时协调录像预热的恢复记录；清理和恢复成功前禁止启动录像。
    std::optional<preview_preparation_snapshot> m_preview_preparation_snapshot;
};

}
#endif

#ifndef SX_APP_CAMERA_SERVICE_H
#define SX_APP_CAMERA_SERVICE_H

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
class camera_service {
public:
    // App先创建并init pipeline；factory/pipeline寿命覆盖本服务。
    // deinit只撤回preview/recording，不释放其他service或公共pipeline。
    camera_service(hal::node_factory& factory, hal::pipeline& pipeline);
    ~camera_service();
    camera_service(const camera_service&) = delete;
    camera_service& operator=(const camera_service&) = delete;
    // 只在相机控制线程查询；其他线程通过controller快照访问。
    camera_status getStatus() const;
    int init();
    int deinit();
    int start();
    int stop();

    // 功能生命周期：准备不出流；停止保留资源，可再次启动。
    // preserve_source由App协调传入：只适配预览，保持当前公共源。
    int preparePreview(bool preserve_source = false);
    int startPreview();
    int stopPreview();
    int releasePreview();
    // 调用方与其他 camera_service 控制接口串行调用；按显示建议重建预览专属资源。
    // 不支持后不再读取，直到预览重新准备；暂时失败可在后续调用中重试。
    // 重配失败恢复旧配置并暂停自动调整；可显式重试恢复。
    int pollDisplayRotation(bool preserve_source = false);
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
    // 供App命令执行器调用；不创建ISP，不改变视频生命周期。
    int queryExposure(hal::exposure_status& value) const;
    int setAutoExposure(bool automatic);
    int setExposureTime(std::uint32_t us);


    // App协调专用业务接口：按值取得原预热/预览意图，不暴露可写状态或HAL节点。
    struct video_state {
        bool preview_prepared;
        bool recording_prepared;
        hal::scl_output_config preview;
        recording_config recording;
        std::optional<recording_request> request;
    };
    video_state videoState() const;
    int previewOutputForSource(const hal::sensor_mode& source, hal::scl_output_config& output) const;
    int reconfigurePreview(const hal::scl_output_config& config, const hal::sensor_mode& mode);
    int restoreRecordingResources(const recording_config& config, const hal::sensor_mode* source);
    int restoreRecordingOutput(const hal::sensor_mode& source, const recording_config& config,
        const hal::scl_output_config& output);
    void completeRecordingRestore(const std::optional<recording_request>& request);
    void resumeAutomaticPreview();
    int restorePreviewPreparation();
private:
    // 保留App业务协调；预览节点需求解析与资源编排由pipeline负责。
    int coordinatePreviewPreparation(const hal::sensor_mode& target);
    int reconfigureRecordingSource(const hal::sensor_mode& target, const recording_request* request,
        const recording_config* exact_config = nullptr, const hal::scl_output_config* exact_output = nullptr);
    int checkPipelineReady() const;
    void resetDisplayRotationQuery();
    int buildPreviewOutputConfig(const hal::hal_display& display,
                                 const hal::sensor_mode& source,
                                 hal::scl_output_config& config) const;
    int selectPreviewSensorMode(hal::display_rotation rotation, hal::sensor_mode& selected) const;
    hal::recording_reconfiguration_request recordingReconfigurationRequest() const;
    // 本服务保留本地业务协调；节点编排交pipeline。
    int prepareRecordingPipeline(const recording_config& config, const hal::sensor_mode* source = nullptr);
    int coordinateRecordingPreparation(const hal::recording_preparation& preparation);
    int restoreRecordingPreparation();
    int buildRecordingPath(std::string& path) const;

    // 外部提供并持有工厂，其生命周期必须覆盖 camera_service。
    hal::node_factory& m_factory;
    // 非拥有指针，构造时由引用保证非空且不允许换绑；App持有公共pipeline。
    // 保留指针访问形式以缩小P1差异；旧空指针保护暂不在本轮清理。
    hal::pipeline* const m_pipeline;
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

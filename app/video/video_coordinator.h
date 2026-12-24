#ifndef SX_APP_VIDEO_COORDINATOR_H
#define SX_APP_VIDEO_COORDINATOR_H
#include "uvc_service.h"
#include "app/recording/board_recording_service.h"
#include "app/camera/camera_service.h"
#include "app/camera/recording_config.h"
#include "app/camera/camera_status.h"
namespace sx_app {
// App业务协调：只迁移已有互斥、接管和恢复，不实现新的完整配置协商。
// App独立持有，借用两个service及公共pipeline，寿命须覆盖本对象。
// 限原App控制线程；析构尽力协调媒体收尾，两个service必须仍存活。
class video_coordinator {
public:
    video_coordinator(camera_service& camera, uvc_service& uvc, hal::pipeline& pipeline, board_recording_service* recording = nullptr);
    ~video_coordinator();
    video_coordinator(const video_coordinator&) = delete;
    video_coordinator& operator=(const video_coordinator&) = delete;
    int startUvc(const hal::uvc_stream_config& config);
    int stopUvc();
    int requestUvcKeyframe();
    int startBoardRecording();
    int stopBoardRecording();
    int refreshBoardRecording();
    bool ownsUvcResources() const;
    bool uvcRecoveryPending() const;
    camera_service& cameraService() const { return m_camera; }
    uvc_service& uvcService() const { return m_uvc; }
    camera_status getStatus() const;
    int init();
    int start();
    int stop();
    int deinit();
    int preparePreview();
    int startPreview();
    int stopPreview();
    int releasePreview();
    int pollDisplayRotation();
    int retryPreviewReconfiguration();
    int prepareRecording(const recording_config& config);
    int prepareRecording(const recording_request& request);
    int startRecording();
    int stopRecording();
    int releaseRecording();
    int getRecordingSelection(resolved_recording_config& selected) const;
    int queryRecordingCapabilities(const recording_capability_query& query, recording_capabilities& capabilities) const;
private:
    void appendUvcStatus(camera_status& status) const;
    int prepareUvcStream(const hal::uvc_stream_config& config);
    int startUvcStream();
    int releaseUvcStream();
    int restoreUvcPreparation();
    int restoreUvcPreview();
    camera_service& m_camera;
    hal::pipeline* const m_pipeline;
    uvc_service& m_uvc;
    board_recording_service* m_board_recording = nullptr;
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
    // 启动事务保留至start成功；失败恢复未完成时继续保留。
    std::optional<uvc_preparation_snapshot> m_uvc_preparation_snapshot;
    bool m_uvc_preview_restore_pending = false;
    std::optional<uvc_preparation_snapshot> m_uvc_preview_baseline;
};
}
#endif

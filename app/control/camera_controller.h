#ifndef SX_APP_CAMERA_CONTROLLER_H
#define SX_APP_CAMERA_CONTROLLER_H

#include "camera_control.h"
#include "app/camera/camera_service.h"
#include "app/video/video_coordinator.h"
#include "hal/hal_orientation_test.h"
#include <array>
#include <mutex>
#include <thread>

namespace sx_app {
// 构造线程即媒体控制线程。App保证两个service及coordinator寿命覆盖controller；
// 创建后camera控制和状态查询只在该线程执行，不与外部直接控制混用。
// controller不拥有业务对象，不建线程；App协调模块负责跨业务收尾。
class camera_controller final : public camera_control_session {
public:
    explicit camera_controller(video_coordinator& coordinator, hal::orientation_test_control* orientation = nullptr);
    ~camera_controller() override;
    camera_controller(const camera_controller&) = delete;
    camera_controller& operator=(const camera_controller&) = delete;
    submission submit(const camera_command& command) override;
    std::optional<camera_result> query(std::uint64_t id) const override;
    camera_control_snapshot query_status() const override;
    std::optional<std::uint64_t> acquire_session() override;
    submission submit_session(std::uint64_t token, const camera_command& command) override;
    bool release_session(std::uint64_t token) override;
    // 仅构造线程调用；每次最多执行一条，返回是否实际执行。
    bool process_one();
    // 由主循环按时调用，与命令同线程；无预览时不轮询。
    void poll_display_rotation();
    // 可由停止入口调用：拒绝新请求、取消排队项；已执行项继续到完成。
    // 不等待在途执行；销毁前调用方须停止所有访问并等待控制线程退出。
    void close();
private:
    struct record {
        camera_result result;
        camera_command command{camera_operation::stop_preview, {}};
    };
    submission enqueue(const camera_command& command); // 调用者已持m_mutex。
    int execute(const camera_command& command, std::optional<recording_capabilities>& capabilities, std::optional<hal::exposure_status>& exposure);
    void publish_state();
    int release_test_orientation();
    int apply_test_rotation(hal::display_rotation rotation);
    camera_service& m_camera;
    video_coordinator& m_video;
    hal::orientation_test_control* m_orientation;
    std::optional<hal::display_rotation> m_test_rotation;
    const std::thread::id m_owner;
    mutable std::mutex m_mutex;
    std::array<record, kCameraResultCapacity> m_records{};
    std::array<std::size_t, kCameraQueueCapacity> m_queue{};
    std::size_t m_head{0};
    std::size_t m_count{0};
    std::size_t m_next_slot{0};
    std::uint64_t m_next_id{1};
    camera_control_snapshot m_snapshot;
    std::uint64_t m_session_token{0};
    std::uint64_t m_next_session_token{1};
};
}
#endif

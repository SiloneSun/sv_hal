#ifndef SX_APP_CAMERA_CONTROL_H
#define SX_APP_CAMERA_CONTROL_H

#include "app/camera/camera_status.h"
#include "hal/hal_isp.h"
#include <cstddef>
#include <array>
#include <cstdint>
#include <optional>

namespace sx_app {
constexpr std::size_t kCameraQueueCapacity = 32;
constexpr std::size_t kCameraResultCapacity = 64;
static_assert(kCameraResultCapacity > kCameraQueueCapacity, "reserve a result slot for the executing request");

enum class camera_operation {
    prepare_preview, start_preview, stop_preview, release_preview,
    prepare_recording, start_recording, stop_recording, release_recording,
    retry_reconfiguration, query_recording_capabilities,
    test_portrait, test_landscape, test_orientation_release, // 仅持有独占会话的测试入口可提交。
    start_uvc, stop_uvc, request_uvc_keyframe, query_exposure, set_auto_exposure, set_exposure_time,
    start_board_recording, stop_board_recording, query_board_recording
};
constexpr std::array<camera_operation, 10> kCameraOperations{{
    camera_operation::prepare_preview, camera_operation::start_preview,
    camera_operation::stop_preview, camera_operation::release_preview,
    camera_operation::prepare_recording, camera_operation::start_recording,
    camera_operation::stop_recording, camera_operation::release_recording,
    camera_operation::retry_reconfiguration, camera_operation::query_recording_capabilities
}};
// 协议无关提示；只用于展示可尝试的操作，真正执行时camera仍独立检查。
enum class availability_reason {
    ready, closed, executing, rotating, queued, state_unavailable,
    not_prepared, already_prepared, already_running, not_running, stop_first,
    no_resources, preview_cleanup_required, recording_cleanup_required,
    recovery_required, recovery_unavailable, nothing_to_recover, exclusively_owned
};
struct operation_availability {
    camera_operation operation{camera_operation::prepare_preview};
    bool enabled{false};
    availability_reason reason{availability_reason::state_unavailable};
};
struct camera_command {
    camera_operation operation{camera_operation::stop_preview};
    recording_request recording; // 仅prepare_recording使用，按值复制用户意图。
    recording_capability_query capability_query; // 仅query_recording_capabilities使用。
    hal::uvc_stream_config uvc; // 仅start_uvc使用；由主机协商后按值提交。
    bool auto_exposure{true}; // 仅set_auto_exposure使用。
    std::uint32_t exposure_us{0}; // 仅set_exposure_time使用，微秒。
};
enum class submission_status { accepted, queue_full, closed, invalid_command, id_exhausted, exclusively_owned };
struct submission {
    submission_status status{submission_status::closed};
    std::uint64_t id{0}; // 只有accepted时有效；仅在本controller生命周期内唯一。
};
enum class request_state { queued, executing, completed, cancelled };
struct camera_result {
    std::uint64_t id{0};
    camera_operation operation{camera_operation::stop_preview};
    request_state state{request_state::queued};
    std::optional<int> camera_status; // 仅completed有值；0表示业务执行成功。
    std::optional<recording_capabilities> capabilities; // 仅能力查询成功时发布。
    std::optional<hal::exposure_status> exposure;
};
struct camera_control_snapshot {
    bool accepting{true};
    std::size_t pending_requests{0};
    std::uint64_t active_request{0};
    bool polling_rotation{false};
    bool exclusively_owned{false}; // 长操作会话占用控制入口，普通提交被拒绝。
    int rotation_poll_status{0};
    int state_query_status{0};
    std::uint64_t revision{0}; // 相机快照发布次数，不是队列变化次数。
    std::array<operation_availability, kCameraOperations.size()> operations{};
    camera_status camera; // 执行期间保留上次完成后快照，active/polling明确标记忙。
};

// App内部相机控制边界；协议模块通过application_control提交业务命令。
// 查询和提交允许多线程访问，不持有HTTP/JSON或平台类型。
// 请求等待超时/客户端断开不取消命令。不提供自动重试；重复提交可能重复执行。
// query无结果表示编号无效或终态已过期，不能理解为未执行或直接自动重发。
// 结果窗口固定64条；只回收终态，排队/执行中的结果始终保留。
class camera_control {
public:
    virtual ~camera_control() = default;
    virtual submission submit(const camera_command& command) = 0;
    virtual std::optional<camera_result> query(std::uint64_t id) const = 0;
    virtual camera_control_snapshot query_status() const = 0;
};
// 协议无关的独占控制会话；令牌只交给持有者，不向网页发布。
// 获取时要求队列空闲且没有录制/异常清理；query/query_status仍可访问。
class camera_control_session : public camera_control {
public:
    virtual std::optional<std::uint64_t> acquire_session() = 0;
    virtual submission submit_session(std::uint64_t token, const camera_command& command) = 0;
    virtual bool release_session(std::uint64_t token) = 0;
};
}
#endif

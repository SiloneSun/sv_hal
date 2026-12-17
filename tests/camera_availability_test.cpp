#include "app/control/camera_availability.h"
#include <cstdlib>

namespace {
void check(bool value) { if (!value) { std::abort(); } return; }
sx_app::operation_availability hint(const sx_app::camera_control_snapshot& state, sx_app::camera_operation operation)
{
    for (const auto& value : sx_app::camera_availability(state)) {
        if (value.operation == operation) { return value; }
    }
    std::abort();
}
}
int main()
{
    using namespace sx_app;
    camera_control_snapshot state;
    check(hint(state, camera_operation::prepare_preview).enabled);
    check(hint(state, camera_operation::prepare_recording).enabled);
    check(!hint(state, camera_operation::start_preview).enabled);
    check(hint(state, camera_operation::start_preview).reason == availability_reason::not_prepared);
    check(!hint(state, camera_operation::release_preview).enabled);
    state.camera.preview_resources_present = true;
    state.camera.preview_prepared = true;
    check(!hint(state, camera_operation::prepare_preview).enabled);
    check(hint(state, camera_operation::start_preview).enabled);
    check(hint(state, camera_operation::release_preview).enabled);
    state.camera.preview_running = true;
    state.camera.preview_runtime_active = true;
    check(!hint(state, camera_operation::start_preview).enabled);
    check(hint(state, camera_operation::stop_preview).enabled);
    check(hint(state, camera_operation::release_preview).reason == availability_reason::stop_first);
    // 启动/停止失败导致prepared=false，残留资源仍须提供释放与停止路径。
    state.camera.preview_prepared = false;
    state.camera.preview_running = false;
    state.camera.preview_cleanup_required = true;
    check(hint(state, camera_operation::release_preview).enabled);
    check(hint(state, camera_operation::stop_preview).enabled);
    check(hint(state, camera_operation::prepare_preview).reason == availability_reason::preview_cleanup_required);
    check(hint(state, camera_operation::prepare_recording).reason == availability_reason::preview_cleanup_required);
    // HAL对任一功能失败都拒绝start，不能只检查待启动的功能。
    state.camera.recording_prepared = true;
    state.camera.recording_resources_present = true;
    check(!hint(state, camera_operation::start_recording).enabled);
    state.camera.preview_cleanup_required = false;
    state.camera.source_restore_pending = true;
    check(!hint(state, camera_operation::release_preview).enabled);
    check(hint(state, camera_operation::release_recording).enabled);
    state.camera.source_restore_pending = false;
    state.camera.reconfiguration_status = hal::CONTROL_INVALID_STATE;
    state.camera.preview_recovery_available = true;
    check(hint(state, camera_operation::retry_reconfiguration).enabled);
    check(!hint(state, camera_operation::start_recording).enabled);
    state.camera.reconfiguration_status = 0;
    state.camera.automatic_reconfiguration_status = hal::CONTROL_INVALID_STATE;
    check(hint(state, camera_operation::retry_reconfiguration).enabled);
    // 无已准备预览时仍可恢复失败的预览准备；禁止绕过旧录像配置恢复。
    state.camera.automatic_reconfiguration_status = hal::CONTROL_OK;
    state.camera.preview_preparation_restore_pending = true;
    state.camera.preview_resources_present = false;
    state.camera.preview_recovery_available = true;
    check(hint(state, camera_operation::retry_reconfiguration).enabled);
    check(hint(state, camera_operation::release_preview).enabled);
    check(hint(state, camera_operation::release_recording).reason == availability_reason::recovery_required);
    check(hint(state, camera_operation::start_recording).reason == availability_reason::recovery_required);
    check(hint(state, camera_operation::prepare_preview).reason == availability_reason::recovery_required);
    state.camera.preview_preparation_restore_pending = false;
    // 来自其他客户端的命令及自动旋转也必须让全部提示进入忙状态。
    state.exclusively_owned = true;
    for (const auto& value : camera_availability(state)) {
        check(!value.enabled && value.reason == availability_reason::exclusively_owned);
    }
    state.exclusively_owned = false;
    state.active_request = 9;
    for (const auto& value : camera_availability(state)) { check(!value.enabled); }
    state.active_request = 0;
    state.polling_rotation = true;
    check(hint(state, camera_operation::release_recording).reason == availability_reason::rotating);
    state.polling_rotation = false;
    state.pending_requests = 1;
    check(hint(state, camera_operation::release_recording).reason == availability_reason::queued);
    state.pending_requests = 0;
    state.state_query_status = hal::CONTROL_INVALID_STATE;
    check(hint(state, camera_operation::release_recording).reason == availability_reason::state_unavailable);
    state.accepting = false;
    check(hint(state, camera_operation::release_recording).reason == availability_reason::closed);
    return 0;
}

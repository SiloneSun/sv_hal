#ifndef SX_APP_CAMERA_AVAILABILITY_H
#define SX_APP_CAMERA_AVAILABILITY_H

#include "camera_control.h"

namespace sx_app {
// 仅检查业务快照；不能将它作为参数校验、硬件能力查询或操作成功保证。
inline availability_reason camera_operation_reason(const camera_status& state, camera_operation operation)
{
    if (state.uvc_restore_pending && operation != camera_operation::stop_uvc &&
        operation != camera_operation::retry_reconfiguration) { return availability_reason::recovery_required; }
    if ((state.uvc_resources_present || state.uvc_stream_resources_ready) &&
        (operation == camera_operation::prepare_recording || operation == camera_operation::start_recording)) {
        return availability_reason::exclusively_owned;
    }
    // 预览准备失败后的源恢复必须先完成，不能绕过录像旧配置恢复记录。
    if (state.preview_preparation_restore_pending) {
        if (operation == camera_operation::release_preview || operation == camera_operation::retry_reconfiguration) {
            return availability_reason::ready;
        }
        return availability_reason::recovery_required;
    }
    const bool restore = state.reconfiguration_status != hal::CONTROL_OK;
    const bool source_restore = state.source_restore_pending;
    const auto cleanup = state.preview_cleanup_required ? availability_reason::preview_cleanup_required :
        state.recording_cleanup_required ? availability_reason::recording_cleanup_required : availability_reason::ready;
    switch (operation) {
    case camera_operation::start_board_recording:
        return state.board_recording_supported && state.uvc_running && !state.board_recording.active
            ? availability_reason::ready : availability_reason::not_running;
    case camera_operation::stop_board_recording:
    case camera_operation::query_board_recording:
        return state.board_recording_supported ? availability_reason::ready : availability_reason::state_unavailable;
    case camera_operation::request_uvc_keyframe:
        return state.uvc_running ? availability_reason::ready : availability_reason::not_running;
    case camera_operation::start_uvc:
        if (state.recording_running || state.recording_runtime_active) { return availability_reason::exclusively_owned; }
        if (state.uvc_cleanup_required) { return availability_reason::recovery_required; }
        return state.uvc_running ? availability_reason::already_running : availability_reason::ready;
    case camera_operation::stop_uvc:
        return state.uvc_resources_present || state.uvc_restore_pending ? availability_reason::ready : availability_reason::no_resources;
    case camera_operation::test_portrait:
    case camera_operation::test_landscape:
    case camera_operation::test_orientation_release:
        return availability_reason::recovery_unavailable; // 测试专用操作不作为普通业务按钮。
    case camera_operation::query_recording_capabilities:
        if (restore || source_restore) { return availability_reason::recovery_required; }
        if (cleanup != availability_reason::ready) { return cleanup; }
        return state.recording_prepared ? availability_reason::ready : availability_reason::not_prepared;
    case camera_operation::prepare_preview:
    case camera_operation::prepare_recording:
        if (restore) { return availability_reason::recovery_required; }
        if (source_restore) { return availability_reason::recording_cleanup_required; }
        if (cleanup != availability_reason::ready) { return cleanup; }
        if (operation == camera_operation::prepare_preview ? state.preview_prepared : state.recording_prepared) {
            return availability_reason::already_prepared;
        }
        return availability_reason::ready;
    case camera_operation::start_preview:
    case camera_operation::start_recording:
        if (restore) { return availability_reason::recovery_required; }
        if (source_restore) { return availability_reason::recording_cleanup_required; }
        // pipeline的start会检查所有feature的失败状态，不能只看当前功能。
        if (cleanup != availability_reason::ready) { return cleanup; }
        if (!(operation == camera_operation::start_preview ? state.preview_prepared : state.recording_prepared)) {
            return availability_reason::not_prepared;
        }
        if (operation == camera_operation::start_preview ? state.preview_running : state.recording_running) {
            return availability_reason::already_running;
        }
        return availability_reason::ready;
    case camera_operation::stop_preview:
    case camera_operation::stop_recording:
        if (restore) { return availability_reason::recovery_required; }
        if (operation == camera_operation::stop_preview ?
            state.preview_running || state.preview_runtime_active :
            state.recording_running || state.recording_runtime_active) { return availability_reason::ready; }
        return availability_reason::not_running;
    case camera_operation::release_preview:
        if (source_restore) { return availability_reason::recording_cleanup_required; }
        if (!state.preview_resources_present) { return availability_reason::no_resources; }
        if (!state.preview_cleanup_required && !restore && (state.preview_running || state.preview_runtime_active)) {
            return availability_reason::stop_first;
        }
        return availability_reason::ready;
    case camera_operation::release_recording:
        if (!state.recording_resources_present && !source_restore) { return availability_reason::no_resources; }
        if (!state.recording_cleanup_required && !restore && (state.recording_running || state.recording_runtime_active)) {
            return availability_reason::stop_first;
        }
        return availability_reason::ready;
    case camera_operation::retry_reconfiguration:
        if (state.uvc_restore_pending) { return availability_reason::ready; }
        if (!restore && !source_restore && state.automatic_reconfiguration_status == hal::CONTROL_OK) {
            return availability_reason::nothing_to_recover;
        }
        if (!state.preview_recovery_available) { return availability_reason::recovery_unavailable; }
        // 首次录像prepare失败且清理尚未完成时，先释放录像恢复源快照。
        if (!restore && source_restore && state.recording_cleanup_required) {
            return availability_reason::recording_cleanup_required;
        }
        return availability_reason::ready;
    }
    return availability_reason::state_unavailable;
}

inline std::array<operation_availability, kCameraOperations.size()>
camera_availability(const camera_control_snapshot& state)
{
    std::array<operation_availability, kCameraOperations.size()> result{};
    for (std::size_t i = 0; i < kCameraOperations.size(); ++i) {
        auto reason = availability_reason::ready;
        if (!state.accepting) { reason = availability_reason::closed; }
        else if (state.exclusively_owned) { reason = availability_reason::exclusively_owned; }
        else if (state.active_request) { reason = availability_reason::executing; }
        else if (state.polling_rotation) { reason = availability_reason::rotating; }
        else if (state.pending_requests) { reason = availability_reason::queued; }
        else if (state.state_query_status != hal::CONTROL_OK) { reason = availability_reason::state_unavailable; }
        else { reason = camera_operation_reason(state.camera, kCameraOperations[i]); }
        result[i] = {kCameraOperations[i], reason == availability_reason::ready, reason};
    }
    return result;
}
}
#endif

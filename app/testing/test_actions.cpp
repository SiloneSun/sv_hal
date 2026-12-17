#include "test_actions.h"
#include "app/control/camera_availability.h"
#include <sstream>
#include <locale>

namespace sx_app {
namespace {
constexpr std::uint32_t kTestBitrate = 2000000; // bit/s，测试写入策略独立于普通录像参数。
template<camera_operation Operation>
bool eligible(const camera_status& state)
{
    if (camera_operation_reason(state, Operation) != availability_reason::ready) { return false; }
    if (Operation == camera_operation::prepare_preview && state.test_rotation &&
        (state.recording_running || state.recording_runtime_active)) {
        // 无预览时模拟旋转仅改变方向来源；录像仍可能锁定在旧比例。
        // 此处只过滤已知的切源冲突，不把其他WOULD_BLOCK当作成功。
        if (state.sensor_query_status != hal::CONTROL_OK || !state.sensor ||
            !state.sensor->width || !state.sensor->height) { return false; }
        const bool landscape = *state.test_rotation == hal::display_rotation::ROTATION_90 ||
                               *state.test_rotation == hal::display_rotation::ROTATION_270;
        const auto width = state.sensor->width;
        const auto height = state.sensor->height;
        return landscape ? std::uint64_t{width} * 9 == std::uint64_t{height} * 16
                         : std::uint64_t{width} * 16 == std::uint64_t{height} * 9;
    }
    return true;
}
template<camera_operation Operation>
camera_command command(const test_config&)
{
    camera_command value;
    value.operation = Operation;
    if (Operation == camera_operation::prepare_recording) {
        value.recording.bitrate_selection = recording_bitrate_selection::explicit_bitrate;
        value.recording.encoder.bitrate_bps = kTestBitrate;
    }
    return value;
}
bool same_source(const camera_status& a, const camera_status& b)
{
    return a.sensor.has_value() == b.sensor.has_value() && (!a.sensor ||
        (a.sensor->width == b.sensor->width && a.sensor->height == b.sensor->height &&
         std::uint64_t{a.sensor->fps_num} * b.sensor->fps_den == std::uint64_t{b.sensor->fps_num} * a.sensor->fps_den));
}
bool same_preview(const camera_status& a, const camera_status& b, bool allow_configuration = false)
{
    return a.preview_prepared == b.preview_prepared && a.preview_running == b.preview_running &&
        a.preview_resources_present == b.preview_resources_present && a.preview_runtime_active == b.preview_runtime_active &&
        (allow_configuration || ((!a.preview_resources_present || same_source(a, b)) && a.preview_output.has_value() == b.preview_output.has_value() &&
            (!a.preview_output || (a.preview_output->width == b.preview_output->width && a.preview_output->height == b.preview_output->height))));
}
bool same_recording_config(const recording_config& a, const recording_config& b)
{
    const auto& x = a.encoder; const auto& y = b.encoder;
    return x.codec == y.codec && x.width == y.width && x.height == y.height &&
        std::uint64_t{x.fps_num} * y.fps_den == std::uint64_t{y.fps_num} * x.fps_den &&
        x.rate_control == y.rate_control && x.bitrate_bps == y.bitrate_bps && x.gop_frames == y.gop_frames;
}
bool same_recording(const camera_status& a, const camera_status& b, bool allow_configuration = false)
{
    return a.recording_prepared == b.recording_prepared && a.recording_running == b.recording_running &&
        a.recording_resources_present == b.recording_resources_present && a.recording_runtime_active == b.recording_runtime_active &&
        (allow_configuration || ((!a.recording_resources_present || same_source(a, b)) && a.recording.has_value() == b.recording.has_value() &&
            (!a.recording || same_recording_config(*a.recording, *b.recording))));
}
template<camera_operation Operation>
bool verify(const camera_status& before, const camera_status& after)
{
    switch (Operation) {
    case camera_operation::prepare_preview:
        return after.preview_prepared && after.preview_resources_present && !after.preview_running && same_recording(before, after, !before.recording_running && !before.recording_runtime_active);
    case camera_operation::start_preview:
        return after.preview_prepared && after.preview_running && after.preview_runtime_active && same_recording(before, after);
    case camera_operation::stop_preview:
        return !after.preview_running && !after.preview_runtime_active && same_recording(before, after);
    case camera_operation::release_preview:
        return !after.preview_resources_present && !after.preview_prepared && !after.preview_runtime_active &&
            !after.preview_running && same_recording(before, after);
    case camera_operation::prepare_recording:
        return after.recording_prepared && after.recording_resources_present && !after.recording_running && same_preview(before, after, true);
    case camera_operation::start_recording:
        return after.recording_prepared && after.recording_running && after.recording_runtime_active && same_preview(before, after);
    case camera_operation::stop_recording:
        return !after.recording_running && !after.recording_runtime_active && same_preview(before, after);
    case camera_operation::release_recording:
        return !after.recording_resources_present && !after.recording_prepared && !after.recording_runtime_active &&
            !after.recording_running && same_preview(before, after);
    default: return false;
    }
}
template<hal::display_rotation Rotation>
bool rotation_eligible(const camera_status& state)
{
    return state.orientation_test_supported && !state.recording_running && !state.recording_runtime_active &&
        (!state.test_rotation || *state.test_rotation != Rotation) && !state.preview_cleanup_required &&
        !state.recording_cleanup_required && !state.source_restore_pending && !state.preview_preparation_restore_pending &&
        state.reconfiguration_status == 0 && state.automatic_reconfiguration_status == 0;
}
bool release_rotation_eligible(const camera_status&) { return false; } // 只作最终清理，不随机抽选。
bool verify_rotation_released(const camera_status&, const camera_status& after) { return !after.test_rotation; }
template<hal::display_rotation Rotation>
bool verify_rotation(const camera_status& before, const camera_status& after)
{
    if (!after.test_rotation || *after.test_rotation != Rotation || !same_preview(before, after, true) ||
        !same_recording(before, after, true)) { return false; }
    // 未准备预览时只切换查询来源，不能改变已有录像预热的任何配置或源。
    if (!after.preview_prepared) { return same_recording(before, after); }
    const bool landscape = Rotation == hal::display_rotation::ROTATION_90;
    if (!after.sensor || !after.preview_output || after.sensor_query_status != 0 || after.preview_query_status != 0 ||
        ((after.sensor->width > after.sensor->height) != landscape) ||
        ((after.preview_output->width > after.preview_output->height) != landscape)) { return false; }
    if (after.recording_prepared && (!after.recording ||
        ((after.recording->encoder.width > after.recording->encoder.height) != landscape))) { return false; }
    if (before.recording && after.recording) {
        auto expected = *before.recording;
        expected.encoder.width = after.recording->encoder.width;
        expected.encoder.height = after.recording->encoder.height;
        // 测试预热固定显式码率；旋转只能调整尺寸，不能改编码策略与时序。
        if (!same_recording_config(expected, *after.recording)) { return false; }
    }
    return true;
}

template<camera_operation Operation>
test_action action(const char* name)
{
    return {Operation, name, eligible<Operation>, command<Operation>, verify<Operation>};
}
}
const test_action_catalog& camera_test_actions()
{
    // 目录的顺序影响随机重放。扩展/更改候选或算法时须更新版本。
    static const test_action_catalog actions{
        action<camera_operation::prepare_preview>("prepare_preview"),
        action<camera_operation::start_preview>("start_preview"),
        action<camera_operation::stop_preview>("stop_preview"),
        action<camera_operation::release_preview>("release_preview"),
        action<camera_operation::prepare_recording>("prepare_recording"),
        action<camera_operation::start_recording>("start_recording"),
        action<camera_operation::stop_recording>("stop_recording"),
        action<camera_operation::release_recording>("release_recording"),
        {camera_operation::test_portrait, "test_portrait", rotation_eligible<hal::display_rotation::ROTATION_0>,
            command<camera_operation::test_portrait>, verify_rotation<hal::display_rotation::ROTATION_0>},
        {camera_operation::test_landscape, "test_landscape", rotation_eligible<hal::display_rotation::ROTATION_90>,
            command<camera_operation::test_landscape>, verify_rotation<hal::display_rotation::ROTATION_90>},
        {camera_operation::test_orientation_release, "test_orientation_release", release_rotation_eligible,
            command<camera_operation::test_orientation_release>, verify_rotation_released}};
    return actions;
}
const test_action* find_test_action(const test_action_catalog& actions, camera_operation operation)
{
    for (const auto& action : actions) { if (action.operation == operation) { return &action; } }
    return nullptr;
}
bool healthy_test_state(const camera_control_snapshot& state)
{
    const auto& c = state.camera;
    return state.state_query_status == 0 && !c.preview_cleanup_required && !c.recording_cleanup_required &&
        !c.recording_failed && !c.source_restore_pending && !c.preview_preparation_restore_pending &&
        c.reconfiguration_status == 0 && c.automatic_reconfiguration_status == 0;
}
const test_action* monkey_selector::next(const test_action_catalog& actions, const camera_control_snapshot& state)
{
    if (!healthy_test_state(state) || state.active_request || state.pending_requests || !state.accepting || state.polling_rotation) { return nullptr; }
    std::size_t count = 0;
    for (const auto& action : actions) { if (action.eligible(state.camera)) { ++count; } }
    if (!count) { return nullptr; }
    // LCG32：溢出按uint32_t定义取模，避免标准库分布实现差异；不用于安全用途。
    m_state = m_state * std::uint32_t{1664525} + std::uint32_t{1013904223};
    auto selected = static_cast<std::size_t>((std::uint64_t{m_state} * count) >> 32);
    for (const auto& action : actions) {
        if (action.eligible(state.camera)) {
            if (selected == 0) { return &action; }
            --selected;
        }
    }
    return nullptr;
}
std::string describe_test_state(const camera_control_snapshot& state)
{
    const auto& c = state.camera;
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "orientation_test=" << c.orientation_test_supported << ',' <<
        (c.test_rotation ? static_cast<int>(*c.test_rotation) : -1) << ";query=" << state.state_query_status
        << ";preview=" << c.preview_prepared << ',' << c.preview_running << ',' << c.preview_resources_present << ',' << c.preview_runtime_active
        << ";recording=" << c.recording_prepared << ',' << c.recording_running << ',' << c.recording_resources_present << ',' << c.recording_runtime_active
        << ";cleanup=" << c.preview_cleanup_required << ',' << c.recording_cleanup_required << ',' << c.preview_cleanup_status << ',' << c.recording_cleanup_status
        << ";recovery=" << c.source_restore_pending << ',' << c.preview_preparation_restore_pending << ',' << c.reconfiguration_status << ',' << c.automatic_reconfiguration_status
        << ";recording_failed=" << c.recording_failed << ";file_created=" << c.recording_file_created << ";file_seq=" << c.recording_sequence
        << ";sensor_query=" << c.sensor_query_status << ";preview_query=" << c.preview_query_status;
    if (c.sensor) { out << ";sensor=" << c.sensor->width << 'x' << c.sensor->height << '@' << c.sensor->fps_num << '/' << c.sensor->fps_den; }
    if (c.preview_output) { out << ";output=" << c.preview_output->width << 'x' << c.preview_output->height; }
    if (c.recording) {
        const auto& encoder = c.recording->encoder;
        out << ";encoder=" << static_cast<int>(encoder.codec) << ',' << encoder.width << 'x' << encoder.height
            << '@' << encoder.fps_num << '/' << encoder.fps_den << ',' << encoder.bitrate_bps;
    }
    return out.str();
}
}

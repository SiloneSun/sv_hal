#include "sigma_308_factory.h"
#ifdef SV_HAL_ENABLE_UAC
#include "audio/sigma_308_audio.h"
#include "audio/sigma_308_av_recorder.h"
#endif
#ifdef SV_HAL_ENABLE_UVC
#include "uvc/sigma_308_uvc.h"
#endif
#include "hal_adaptor/zhiyun/zhiyun_gimbal.h"
#include <cstdlib>
#include "bsp/308g/screen_orientation.h"
#include "sigma_308_sensor.h"
#include "sigma_308_isp.h"
#include "sigma_308_scl.h"
#include "sigma_308_frame_sink.h"
#include "sigma_308_linux_fb.h"
#include "sigma_308_venc.h"
#include "sigma_308_bitstream_sink.h"
#include "sigma_308_pipeline_backend.h"

namespace hal_adaptor {

std::unique_ptr<hal::pipeline_backend> sigma_308_factory::create_pipeline_backend()
{
    return std::make_unique<sigma_308_pipeline_backend>();
}

std::unique_ptr<hal::gimbal_hal> sigma_308_factory::create_gimbal()
{
    // 参考PocketManager的308G接线：ttyS2、921600。路径只在平台层选择。
    const auto* path = std::getenv("SV_HAL_GIMBAL_DEVICE");
    return std::make_unique<zhiyun_gimbal>(path && *path ? path : "/dev/ttyS2");
}

#ifdef SV_HAL_ENABLE_UVC
std::unique_ptr<hal::uvc_device> sigma_308_factory::create_uvc(hal::node_id id)
{
    if (id != hal::kDefaultNodeId || uvc_device_created) { return nullptr; }
    if (!uvc_runtime) { uvc_runtime = std::make_shared<bsp_308g::uvc_runtime>(); }
    auto device = std::make_unique<sigma_308_uvc_device>(uvc_runtime);
    uvc_device_created = true;
    return device;
}
#endif
#ifdef SV_HAL_ENABLE_UAC
std::unique_ptr<hal::uac_device> sigma_308_factory::create_uac()
{
    if (uac_device_created) { return nullptr; }
    if (!audio_runtime) { audio_runtime = std::make_shared<bsp_308g::uac_runtime>(); }
    auto device = std::make_unique<sigma_308_uac_device>(audio_runtime);
    uac_device_created = true; return device;
}
#endif
sigma_308_factory::sigma_308_factory() = default;
sigma_308_factory::~sigma_308_factory() { bsp_308g::set_screen_orientation_test(false); }
int sigma_308_factory::set_test_enabled(bool enabled)
{
    bsp_308g::set_screen_orientation_test(enabled);
    return hal::CONTROL_OK;
}
int sigma_308_factory::set_test_rotation(hal::display_rotation rotation)
{
    if (rotation != hal::display_rotation::ROTATION_0 && rotation != hal::display_rotation::ROTATION_90) {
        return hal::CONTROL_UNSUPPORTED;
    }
    return bsp_308g::set_test_screen_orientation(rotation == hal::display_rotation::ROTATION_0
        ? bsp_308g::screen_orientation::portrait : bsp_308g::screen_orientation::landscape)
        ? hal::CONTROL_OK : hal::CONTROL_INVALID_STATE;
}

std::int32_t sigma_308_factory::query_node_support(hal::HW_TYPE type, hal::node_id id) const
{
    if (type <= hal::HW_TYPE_UNKNOWN || type > hal::HW_TYPE_AV_RECORDER) {
        return hal::CONTROL_INVALID_ARGUMENT;
    }
    if (type == hal::HW_TYPE_SCL) {
        return id == kRealtimeSclId || id == kRdmaSclId ?
            hal::CONTROL_OK : hal::CONTROL_UNSUPPORTED;
    }
    if (id != hal::kDefaultNodeId) { return hal::CONTROL_UNSUPPORTED; }
#ifdef SV_HAL_ENABLE_UVC
    if (type == hal::HW_TYPE_UVC_SINK) { return hal::CONTROL_OK; }
#endif
#ifdef SV_HAL_ENABLE_UAC
    if (type == hal::HW_TYPE_AUDIO_CAPTURE || type == hal::HW_TYPE_UAC_SINK || type == hal::HW_TYPE_AV_RECORDER) { return hal::CONTROL_OK; }
#endif
    switch (type) {
    case hal::HW_TYPE_SENSOR:
    case hal::HW_TYPE_ISP:
    case hal::HW_TYPE_SCL:
    case hal::HW_TYPE_FRAME_SINK:
    case hal::HW_TYPE_LINUX_FB:
    case hal::HW_TYPE_VENC:
    case hal::HW_TYPE_BITSTREAM_SINK:
        return hal::CONTROL_OK;
    default: return hal::CONTROL_UNSUPPORTED;
    }
}

hal::node_creation_result
sigma_308_factory::create_node(hal::HW_TYPE hw_type, hal::node_id id)
{
    if (hw_type == hal::HW_TYPE_SCL) {
        if (id != kRealtimeSclId && id != kRdmaSclId) {
            return {hal::CONTROL_UNSUPPORTED, nullptr};
        }
        return {hal::CONTROL_OK, std::make_shared<sigma_308_scl>(id)};
    }
    if (id != hal::kDefaultNodeId) { return {hal::CONTROL_UNSUPPORTED, nullptr}; }
#ifdef SV_HAL_ENABLE_UVC
    if (hw_type == hal::HW_TYPE_UVC_SINK) {
        if (!uvc_runtime || !uvc_device_created) { return {hal::CONTROL_INVALID_STATE, nullptr}; }
        return {hal::CONTROL_OK, std::make_shared<sigma_308_uvc_sink>(uvc_runtime)};
    }
#endif
#ifdef SV_HAL_ENABLE_UAC
    if (hw_type == hal::HW_TYPE_AV_RECORDER) { return {hal::CONTROL_OK, std::make_shared<sigma_308_av_recorder>()}; }
    if (hw_type == hal::HW_TYPE_AUDIO_CAPTURE) { return {hal::CONTROL_OK, std::make_shared<sigma_308_audio_capture>()}; }
    if (hw_type == hal::HW_TYPE_UAC_SINK) {
        if (!audio_runtime || !uac_device_created) { return {hal::CONTROL_INVALID_STATE, nullptr}; }
        return {hal::CONTROL_OK, std::make_shared<sigma_308_uac_sink>(audio_runtime)};
    }
#endif
    switch (hw_type) {
    case hal::HW_TYPE_SENSOR:
        return {hal::CONTROL_OK, std::make_shared<sigma_308_sensor>()};
    case hal::HW_TYPE_ISP:
        return {hal::CONTROL_OK, std::make_shared<sigma_308_isp>()};
    case hal::HW_TYPE_FRAME_SINK:
        return {hal::CONTROL_OK, std::make_shared<sigma_308_frame_sink>()};
    case hal::HW_TYPE_LINUX_FB:
        return {hal::CONTROL_OK, std::make_shared<sigma_308_linux_fb>()};
    case hal::HW_TYPE_VENC:
        return {hal::CONTROL_OK, std::make_shared<sigma_308_venc>()};
    case hal::HW_TYPE_BITSTREAM_SINK:
        return {hal::CONTROL_OK, std::make_shared<sigma_308_bitstream_sink>()};
    default:
        return {hal::CONTROL_UNSUPPORTED, nullptr};
    }
}

}

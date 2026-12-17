#include "sigma_308_factory.h"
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
    if (type <= hal::HW_TYPE_UNKNOWN || type > hal::HW_TYPE_BITSTREAM_SINK) {
        return hal::CONTROL_INVALID_ARGUMENT;
    }
    if (type == hal::HW_TYPE_SCL) {
        return id == kRealtimeSclId || id == kRdmaSclId ?
            hal::CONTROL_OK : hal::CONTROL_UNSUPPORTED;
    }
    if (id != hal::kDefaultNodeId) { return hal::CONTROL_UNSUPPORTED; }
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

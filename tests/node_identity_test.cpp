#include "hal/hal_node_identity.h"
#include <cstdlib>
#include <iostream>

namespace {
void check(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
    return;
}
}

int main()
{
    check(hal::make_node_name(hal::HW_TYPE_SCL, 0) == "scl_0", "canonical SCL name");
    check(hal::make_node_name(hal::HW_TYPE_SCL, 1) == "scl_1", "different instance ids");
    check(hal::make_node_name(hal::HW_TYPE_ISP, 1) == "isp_1", "type distinguishes identities");
    // 名称生成不查询平台，也不受平台实例数量限制。
    check(hal::make_node_name(hal::HW_TYPE_SCL, 4294967295u) == "scl_4294967295",
          "all node_id values have stable names for known types");
    check(hal::make_node_name(hal::HW_TYPE_UNKNOWN, 0).empty(), "unknown type has no node name");
    check(hal::make_node_name(static_cast<hal::HW_TYPE>(-1), 0).empty(),
          "invalid type has no node name");
    check(hal::make_node_name(hal::HW_TYPE_SENSOR, 0) == "sensor_0", "sensor name");
    check(hal::make_node_name(hal::HW_TYPE_VENC, 0) == "venc_0", "encoder name");
    check(hal::make_node_name(hal::HW_TYPE_FRAME_SINK, 0) == "frame_sink_0", "frame sink name");
    check(hal::make_node_name(hal::HW_TYPE_LINUX_FB, 0) == "linux_fb_0", "display name");
    check(hal::make_node_name(hal::HW_TYPE_BITSTREAM_SINK, 0) == "bitstream_sink_0",
          "bitstream sink name");
    check(hal::make_node_name(hal::HW_TYPE_UVC_SINK, 0) == "uvc_sink_0", "UVC identity");
    return 0;
}

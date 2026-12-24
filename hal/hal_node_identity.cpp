#include "hal_node_identity.h"

namespace hal {

std::string make_node_name(HW_TYPE type, node_id id)
{
    const char* prefix = nullptr;
    switch (type) {
    case HW_TYPE_SENSOR: prefix = "sensor"; break;
    case HW_TYPE_ISP: prefix = "isp"; break;
    case HW_TYPE_SCL: prefix = "scl"; break;
    case HW_TYPE_VENC: prefix = "venc"; break;
    case HW_TYPE_FRAME_SINK: prefix = "frame_sink"; break;
    case HW_TYPE_LINUX_FB: prefix = "linux_fb"; break;
    case HW_TYPE_BITSTREAM_SINK: prefix = "bitstream_sink"; break;
    case HW_TYPE_UVC_SINK: prefix = "uvc_sink"; break;
    case HW_TYPE_AUDIO_CAPTURE: prefix = "audio_capture"; break;
    case HW_TYPE_UAC_SINK: prefix = "uac_sink"; break;
    case HW_TYPE_AV_RECORDER: prefix = "av_recorder"; break;
    default: return {};
    }
    return std::string(prefix) + "_" + std::to_string(id);
}

}

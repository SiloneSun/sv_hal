#ifndef SX_APP_RECORDING_CONFIG_H
#define SX_APP_RECORDING_CONFIG_H

#include "hal/hal_venc.h"

namespace sx_app {

// 首版业务明确选择的参数；后续准备流程也可先查询编码器配置再调整。
struct recording_config {
    hal::venc_config encoder{
        hal::video_codec::H264,
        3840, 2160,
        30, 1,
        hal::rate_control_mode::CBR,
        20000000,
        30
    };
};

}
#endif

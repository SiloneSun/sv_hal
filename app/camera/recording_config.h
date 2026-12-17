#ifndef SX_APP_RECORDING_CONFIG_H
#define SX_APP_RECORDING_CONFIG_H

#include "hal/hal_venc.h"
#include "hal/hal_sensor.h"
#include <vector>

namespace sx_app {

// 具体执行配置，供现有 prepareRecording 接口使用；不表达自动选择意图。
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

enum class recording_size_selection { automatic_maximum, explicit_size };
enum class recording_bitrate_selection { recommended, explicit_bitrate };

// 用户意图，与 recording_config 的具体执行参数分开。
// 本请求由规格选择函数解析，不能直接传给旧 prepareRecording 接口。
struct recording_request {
    recording_size_selection size_selection = recording_size_selection::automatic_maximum;
    recording_bitrate_selection bitrate_selection = recording_bitrate_selection::recommended;
    hal::venc_config encoder{
        hal::video_codec::H264,
        0, 0, // 自动最大时忽略；指定尺寸时必须匹配筛选后的候选项。
        30, 1,
        hal::rate_control_mode::CBR,
        0, // bit/s；推荐模式取表内值，显式模式必须提供非零值。
        30
    };
};

// 能力查询只指定编码与帧率，不以用户草稿尺寸缩小列表。
struct recording_capability_query {
    hal::video_codec codec{hal::video_codec::H264};
    std::uint32_t fps_num{30};
    std::uint32_t fps_den{1};
};
struct recording_capabilities {
    recording_capability_query query;
    hal::sensor_mode sensor; // 查询时实际模式；不是ROI尺寸或未来承诺。
    std::vector<hal::venc_profile> profiles; // 推荐码率单位bit/s。
};

struct resolved_recording_config {
    recording_request request; // 原始意图，方向切换后可以重新解析。
    recording_config config;   // 本次选择得到的具体执行参数。
};

}
#endif

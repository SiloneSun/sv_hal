#include "venc_profiles.h"

namespace bsp_308g {

namespace {

std::vector<venc_profile> build_venc_profiles()
{
    // 配置数据参考 sv_stream_demo/camera/ICameraPipe.h 的 ENCODE_INFO_DEFAULT
    // 及 UVC_H264_BITRATE_CONFIG/UVC_MJPEG_BITRATE_CONFIG，在本项目独立维护。
    // 旧表值为 N*1024，sv_venc 还会再乘 1024；这里统一换算为 bit/s。
    constexpr std::uint32_t kLegacyBitrateUnit = 1024u * 1024u;
    constexpr std::uint32_t kDefaultFps = 30;
    std::vector<venc_profile> result;
    const struct { std::uint32_t width, height, bitrate; } h26x[] = {
        {3840, 2160, 80}, {2688, 1512, 50}, {1920, 1080, 30},
        {1280, 720, 20}, {2160, 2160, 50}, {1080, 1080, 30},
        {1080, 1920, 30}, {720, 1280, 20}
    };
    // H265 采用同尺寸 H264 建议码率；未声明 120fps 档或高度超过
    // 当前 adaptor 2160 限制的档位，不能仅因参考表存在便宣称支持。
    for (const auto codec : {profile_codec::h264, profile_codec::h265}) {
        for (const auto& item : h26x) {
            result.push_back({codec, item.width, item.height, kDefaultFps,
                              item.bitrate * kLegacyBitrateUnit});
        }
    }
    const struct { std::uint32_t width, height, bitrate; } mjpeg[] = {
        {3840, 2160, 180}, {1920, 1080, 180}, {1280, 720, 50},
        {1080, 1920, 180}, {720, 1280, 50}
    };
    for (const auto& item : mjpeg) {
        result.push_back({profile_codec::mjpeg, item.width, item.height, kDefaultFps,
                          item.bitrate * kLegacyBitrateUnit});
    }
    return result;
}

}

const std::vector<venc_profile>& get_venc_profiles()
{
    static const auto profiles = build_venc_profiles();
    return profiles;
}

}

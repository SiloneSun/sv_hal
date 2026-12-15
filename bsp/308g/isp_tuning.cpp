// SX_MP_PORT_BEGIN: from base f10aa15aaa9abd813af4ec7b8026010aca4d7929, author wuguolin <wuguolin@seevision.cn>, local snapshot of sv_stream_demo/camera/isptune/sv_isp_pocket.cpp
#include "utils/log.h"
#include "isp_tuning.h"

#include <cstring>
#include <mutex>

#include "sv_isp_dev.h"

namespace bsp_308g {

namespace
{
// Gain unit shared with IspTuneService and Pocket UI.
// UI value 100 is 1x platform gain (1024); UI value 6400 is 64x (65536).
constexpr std::uint32_t kUiGainMin = 100;
constexpr std::uint32_t kUiGainMax = 6400;
constexpr std::uint32_t kGainBase = 1024;
constexpr std::uint32_t kFallbackMinGain = 1024;
constexpr std::uint32_t kFallbackMaxSensorGain = 32768;
constexpr std::uint32_t kFallbackMaxIspGain = 2048;

struct AutoGainProfile
{
    std::uint32_t maxUiGain;
    std::uint32_t maxSensorGain;
    std::uint32_t maxIspGain;
    std::uint32_t numPoints;
};

const AutoGainProfile *findAutoGainProfile(std::uint32_t min_gain,
                                           std::uint32_t max_gain)
{
    static constexpr AutoGainProfile kProfiles[] = {
        {100,  1024, 1024, 2},
        {200,  2048, 1024, 3},
        {400,  4096, 1024, 4},
        {800,  8192, 1024, 5},
        {1600, 16384, 1024, 6},
        {3200, 32768, 1024, 7},
        {6400, 32768, 2048, 15},
    };

    if (min_gain != kUiGainMin)
    {
        return nullptr;
    }

    for (const AutoGainProfile &profile : kProfiles)
    {
        if (profile.maxUiGain == max_gain)
        {
            return &profile;
        }
    }
    return nullptr;
}

// Pocket 锐度和 2D 降噪使用 0~5 档。0 档保持 IQ Bin 原始值不变，
// 5 档达到对应结构体成员允许设置的最大值。
constexpr std::uint32_t kImageAdjustLevelMin = 0;
constexpr std::uint32_t kImageAdjustLevelMax = 5;

// 将 [默认值, 最大值] 的差值分成 5 份：
// 当前值 = 默认值 + (最大值 - 默认值) * 档位 / 5。
// 使用 64 位中间值，避免乘法计算时溢出。
std::uint32_t interpolateDefaultToMax(std::uint32_t default_value,
                                      std::uint32_t max_value,
                                      std::uint32_t level)
{
    level = level > kImageAdjustLevelMax ? kImageAdjustLevelMax : level;
    if (default_value >= max_value)
    {
        return default_value;
    }

    return default_value + static_cast<std::uint32_t>(
        static_cast<std::uint64_t>(max_value - default_value) * level /
        kImageAdjustLevelMax);
}

// Convert the UI ISO-style value to the AE table/manual-exposure total gain.
std::uint32_t uiGainToTotalGain(std::uint32_t gain)
{
    return static_cast<std::uint32_t>(
        static_cast<std::uint64_t>(gain) * kGainBase / 100);
}

// Convert the real SensorGain x ISPGain product back to the UI gain unit.
std::uint32_t totalGainToUiGain(std::uint32_t total_gain)
{
    return static_cast<std::uint32_t>(
        (static_cast<std::uint64_t>(total_gain) * 100 + kGainBase / 2) /
        kGainBase);
}

// Use SensorGain first. ISPGain is used only when the requested total gain
// exceeds the platform SensorGain limit.
std::uint32_t sensorGainForTotalGain(std::uint32_t total_gain,
                                     std::uint32_t platform_max_sensor_gain,
                                     std::uint32_t platform_max_isp_gain)
{
    std::uint32_t sensor_gain = total_gain < platform_max_sensor_gain
        ? total_gain
        : platform_max_sensor_gain;

    if (platform_max_isp_gain == 0)
    {
        return sensor_gain;
    }

    const std::uint32_t required_sensor_gain = static_cast<std::uint32_t>(
        (static_cast<std::uint64_t>(total_gain) * kGainBase +
         platform_max_isp_gain - 1) /
        platform_max_isp_gain);
    if (required_sensor_gain > sensor_gain)
    {
        sensor_gain = required_sensor_gain;
    }

    return sensor_gain > platform_max_sensor_gain ?
        platform_max_sensor_gain : sensor_gain;
}

// SLD 的 120 fps 画面更容易暴露 Bayer 插值和过锐化造成的锯齿。
// 该比例只作用于直接决定边缘观感的强度和 EdgeGain，不能扩大到
// ISO/运动相关的内部阈值，否则不同场景会出现非预期的整体变软。
constexpr std::uint32_t kSlowMotionSharpnessPercent = 70;
constexpr MI_U8 kSlowMotionFalseColorStrength = 8;

template <typename T, std::size_t N>
void scaleByPercent(T (&values)[N], std::uint32_t percent)
{
    for (std::size_t i = 0; i < N; ++i)
    {
        values[i] = static_cast<T>(
            static_cast<std::uint64_t>(values[i]) * percent / 100);
    }
    return;
}

void reduceSlowMotionSharpness(MI_ISP_IQ_SharpnessParam_t &param)
{
    // UD/D 和 EdgeGain 是基础锐化的直接输出强度；保留其余自适应参数，
    // 仍由当前 IQ Bin 按 ISO、纹理和运动状态选择合适的处理方式。
    scaleByPercent(param.u8SharpnessUD, kSlowMotionSharpnessPercent);
    scaleByPercent(param.u8SharpnessD, kSlowMotionSharpnessPercent);
    param.u16EdgeGain = static_cast<MI_U16>(
        static_cast<std::uint64_t>(param.u16EdgeGain) *
        kSlowMotionSharpnessPercent / 100);
    return;
}

void reduceSlowMotionSharpnessEx(MI_ISP_IQ_SharpnessExParam_t &param)
{
    // SharpnessEx 与基础锐化采用同一原则，避免双通路叠加放大锯齿。
    scaleByPercent(param.u8Sharpness, kSlowMotionSharpnessPercent);
    param.u16EdgeGain = static_cast<MI_U16>(
        static_cast<std::uint64_t>(param.u16EdgeGain) *
        kSlowMotionSharpnessPercent / 100);
    return;
}

void reduceSlowMotionSharpness(MI_ISP_IQ_SharpnessType_t &sharpness,
                               MI_ISP_IQ_SharpnessExType_t &sharpness_ex)
{
    // SLD 期间可能处于 Auto 或 Manual IQ；两套表都调整，避免模式切换后
    // 突然恢复为高锐度。原始内容由 snapshot 在退出 SLD 时完整还原。
    for (std::int32_t i = 0; i < MI_ISP_AUTO_NUM; ++i)
    {
        reduceSlowMotionSharpness(sharpness.stAuto.stParaAPI[i]);
        reduceSlowMotionSharpnessEx(sharpness_ex.stAuto.stParaAPI[i]);
    }
    reduceSlowMotionSharpness(sharpness.stManual.stParaAPI);
    reduceSlowMotionSharpnessEx(sharpness_ex.stManual.stParaAPI);
    return;
}
}

// Construction
isp_tuning::isp_tuning(std::string strname,
                             std::shared_ptr<sv::sv_isp_dev> dev,
                             int ispid,
                             std::vector<uint32_t> sensorid,
                             bool mirror,
                             bool flip,
                             isp_rotate rotate)
    : sv::sv_isp(strname, dev, ispid, std::move(sensorid), mirror, flip, rotate)
{
    // The generic base class defaults to 0~255. Pocket overrides use the
    // UI-facing 100~6400 unit, so initialize the inherited cached values here.
    exposureGainRangeMin_ = kUiGainMin;
    exposureGainRangeMax_ = kUiGainMax;
    manualExposureGain_ = kUiGainMin;

    // Pocket 图像调节使用 0~5 档，而不是基类的 0~255。缓存初始值设为
    // 0，避免开启降噪时把继承得到的默认值 128 裁剪成 Pocket 的 5 档。
    sharpnessLevel_ = kImageAdjustLevelMin;
    denoise2DLevel_ = kImageAdjustLevelMin;
}

// Factory
std::shared_ptr<isp_tuning> isp_tuning::get_instance(std::string strname,
                                                           int ispid,
                                                           std::vector<uint32_t> sensorid,
                                                           std::string str_iq_bin_file,
                                                           std::string str_iq_calibre_file,
                                                           bool mirror,
                                                           bool flip,
                                                           isp_rotate rotate)
{
    std::lock_guard<std::mutex> lock(sv::sv_isp::g_mtx);

    std::shared_ptr<sv::sv_isp_dev> dev = sv::sv_isp_dev::get_instance(ispid);
    if (dev == nullptr)
    {
        SV_LOG_TRACE("bsp.iq", "trace");
        return nullptr;
    }

    std::shared_ptr<isp_tuning> chn(
        new isp_tuning(strname, dev, ispid, std::move(sensorid), mirror, flip, rotate));
    if (chn->get_chnid() == sv::MAX_ISP_CHN_COUNT)
    {
        return nullptr;
    }

    if (!chn->init())
    {
        return nullptr;
    }

    chn->record_bin_file(str_iq_bin_file, str_iq_calibre_file);
    return chn;
}

// Pocket-specific overrides
std::int32_t isp_tuning::SetAntibandingMode(AntibandingMode_e mode)
{
    MI_ISP_AE_FlickerExType_t temp {};
    SV_RETURN_STATUS_IF_ERROR("bsp.iq", MI_ISP_AE_GetFlickerEx(get_isp_devid(), get_isp_chnid(), &temp));

    SV_LOG_INFO("bsp.iq", "SDK-ISP %s(%u)", __FUNCTION__, mode);
    switch (mode)
    {
        case ANTIBANDING_MODE_AUTO:
            temp.bEnable = E_SS_AE_TRUE;
            temp.enOpType = E_SS_AE_OP_TYP_AUTO;
            break;
        case ANTIBANDING_MODE_OFF:
            temp.bEnable = E_SS_AE_FALSE;
            break;
        case ANTIBANDING_MODE_50HZ:
            temp.bEnable = E_SS_AE_TRUE;
            temp.enOpType = E_SS_AE_OP_TYP_MANUAL;
            temp.eFlickerType = E_SS_AE_FLICKER_TYPE_DETECT_50HZ;
            break;
        case ANTIBANDING_MODE_60HZ:
            temp.bEnable = E_SS_AE_TRUE;
            temp.enOpType = E_SS_AE_OP_TYP_MANUAL;
            temp.eFlickerType = E_SS_AE_FLICKER_TYPE_DETECT_60HZ;
            break;
        default:
            SV_LOG_ERROR("bsp.iq", "SDK-ISP %s(%u) NOT SUPPORT", __FUNCTION__, mode);
            return -1;
    }

    SV_LOG_DEBUG("bsp.iq", "set Anti_Flicker_ex bEnable:%d,eoptype:%d, eFlickerType:%d",
         temp.bEnable,
         temp.enOpType,
         temp.eFlickerType);

    SV_RETURN_STATUS_IF_ERROR("bsp.iq", MI_ISP_AE_SetFlickerEx(get_isp_devid(), get_isp_chnid(), &temp));
    antibandingMode_ = mode;
    if (exposureMode_ == EXPOSURE_MODE_FOLLOW)
    {
        SV_RETURN_STATUS_IF_ERROR("bsp.iq", SetExposureFollowInfoInternal(lastFollowInfoShutter,
                                                       lastFollowInfoGain,
                                                       lastFollowInfoFnumber));
    }
    return 0;
}

std::int32_t isp_tuning::GetCurrentExposureTimeAndGain(std::uint32_t &time,
                                                          std::uint32_t &gain)
{
    constexpr std::uint32_t kMinTime = 100;
    constexpr std::uint32_t kMaxTime = 100000;

    MI_ISP_AE_ExpoInfoType_t result {};
    SV_RETURN_STATUS_IF_ERROR("bsp.iq", MI_ISP_AE_QueryExposureInfo(get_isp_devid(), get_isp_chnid(), &result));

    time = clipRange(result.stExpoValueLong.u32US, kMinTime, kMaxTime);

    // QueryExposureInfo returns platform gains with 1024 as 1x. Convert their
    // product to total gain first, then return the UI value to IspTuneService.
    std::uint32_t total_gain = static_cast<std::uint32_t>(
        static_cast<std::uint64_t>(result.stExpoValueLong.u32SensorGain) *
        result.stExpoValueLong.u32ISPGain / kGainBase);
    total_gain = clipRange(total_gain,
                           uiGainToTotalGain(kUiGainMin),
                           uiGainToTotalGain(kUiGainMax));
    gain = clipRange(totalGainToUiGain(total_gain), kUiGainMin, kUiGainMax);

    // SV_LOG_INFO("bsp.iq", "SDK-ISP %s(ret %u, %u)", __FUNCTION__, time, gain);
    return 0;
}

std::int32_t isp_tuning::SetExposureGainRange(std::uint32_t minGain,
                                                 std::uint32_t maxGain)
{
    SV_LOG_INFO("bsp.iq", "SDK-ISP %s(%u, %u)", __FUNCTION__, minGain, maxGain);

    if (minGain > maxGain)
    {
        SV_LOG_ERROR("bsp.iq", "SDK-ISP %s(minGain %u cannot greater than maxGain %u)",
             __FUNCTION__, minGain, maxGain);
        return -1;
    }

    minGain = clipRange(minGain, kUiGainMin, kUiGainMax);
    maxGain = clipRange(maxGain, kUiGainMin, kUiGainMax);
    exposureGainRangeMin_ = minGain;
    exposureGainRangeMax_ = maxGain;

    SV_RETURN_STATUS_IF_ERROR("bsp.iq", SetExposureTimeAndGainRangeInternal(exposureTimeRangeMin_,
                                                         exposureTimeRangeMax_,
                                                         minGain,
                                                         maxGain));
    return 0;
}

std::int32_t isp_tuning::SetExposureMode(ExposureMode_e mode)
{
    // 基类切到Manual时会立即写一次currentManualExpo，因此必须在调用
    // 基类接口之前恢复初始化时读取到的SensorGain上限。
    if (mode == EXPOSURE_MODE_MANUAL)
    {
        sanitizeOriginalExposureLimit(__FUNCTION__);
        SV_RETURN_STATUS_IF_ERROR("bsp.iq", SetExposureLimitMaxGain(
            originalExpoLimit.u32MaxSensorGain,
            originalExpoLimit.u32MaxISPGain));
    }

    return sv::sv_isp_iq::SetExposureMode(mode);
}

std::int32_t isp_tuning::SetManualExposureGain(std::uint32_t gain)
{
    SV_LOG_INFO("bsp.iq", "SDK-ISP %s(%u)", __FUNCTION__, gain);

    gain = clipRange(gain, kUiGainMin, kUiGainMax);
    manualExposureGain_ = gain;

    sanitizeOriginalExposureLimit(__FUNCTION__);

    // 防止 Manual 模式运行期间仍保留 Auto 档位的增益上限。
    SV_RETURN_STATUS_IF_ERROR("bsp.iq", SetExposureLimitMaxGain(
        originalExpoLimit.u32MaxSensorGain,
        originalExpoLimit.u32MaxISPGain));

    // Examples: 100 -> Sensor 1024 / ISP 1024;
    // 1600 -> Sensor 16384 / ISP 1024;
    // 3200 -> Sensor 32768 / ISP 1024;
    // 6400 -> Sensor 32768 / ISP 2048.
    const std::uint32_t total_gain = uiGainToTotalGain(gain);
    currentManualExpo.u32SensorGain = sensorGainForTotalGain(
        total_gain,
        originalExpoLimit.u32MaxSensorGain,
        originalExpoLimit.u32MaxISPGain);
    if (currentManualExpo.u32SensorGain == 0)
    {
        SV_LOG_ERROR("bsp.iq", "SDK-ISP %s invalid calc sensor gain: ui_gain=%u total_gain=%u originalLimit Sensor=%u~%u ISP=%u~%u",
             __FUNCTION__,
             gain,
             total_gain,
             originalExpoLimit.u32MinSensorGain,
             originalExpoLimit.u32MaxSensorGain,
             originalExpoLimit.u32MinISPGain,
             originalExpoLimit.u32MaxISPGain);
        return -1;
    }
    currentManualExpo.u32ISPGain = static_cast<std::uint32_t>(
        static_cast<std::uint64_t>(total_gain) * kGainBase /
        currentManualExpo.u32SensorGain);

    if (exposureMode_ == EXPOSURE_MODE_MANUAL)
    {
        SV_RETURN_STATUS_IF_ERROR("bsp.iq", MI_ISP_AE_SetManualExpo(get_isp_devid(),
                                                 get_isp_chnid(),
                                                 &currentManualExpo));
    }
    return 0;
}

std::int32_t isp_tuning::SetExposureLimitMaxGain(
    std::uint32_t maxSensorGain,
    std::uint32_t maxIspGain)
{
    if (maxSensorGain == 0 || maxIspGain == 0)
    {
        SV_LOG_ERROR("bsp.iq", "SDK-ISP %s reject invalid max gain Sensor=%u ISP=%u",
             __FUNCTION__, maxSensorGain, maxIspGain);
        return -1;
    }

    MI_ISP_AE_ExpoLimitType_t exposure_limit {};
    SV_RETURN_STATUS_IF_ERROR("bsp.iq", MI_ISP_AE_GetExposureLimit(get_isp_devid(),
                                                get_isp_chnid(),
                                                &exposure_limit));

    // 使用当前 Exposure Limit 作为基础，只修改最大 Sensor/ISP Gain，避免
    // 覆盖运行期间已经生效的 Shutter、FNum 等其它限制。
    if (exposure_limit.u32MaxSensorGain != maxSensorGain ||
        exposure_limit.u32MaxISPGain != maxIspGain)
    {
        SV_LOG_DEBUG("bsp.iq", "SDK-ISP set exposure limit max_gain: Sensor %u -> %u, ISP %u -> %u",
             exposure_limit.u32MaxSensorGain,
             maxSensorGain,
             exposure_limit.u32MaxISPGain,
             maxIspGain);
        exposure_limit.u32MaxSensorGain = maxSensorGain;
        exposure_limit.u32MaxISPGain = maxIspGain;
        SV_RETURN_STATUS_IF_ERROR("bsp.iq", MI_ISP_AE_SetExposureLimit(get_isp_devid(),
                                                    get_isp_chnid(),
                                                    &exposure_limit));
    }
    return 0;
}

void isp_tuning::sanitizeOriginalExposureLimit(const char *caller)
{
    if (originalExpoLimit.u32MaxSensorGain != 0 &&
        originalExpoLimit.u32MaxISPGain != 0)
    {
        return;
    }

    SV_LOG_ERROR("bsp.iq", "SDK-ISP %s recover invalid original exposure limit Sensor=%u~%u ISP=%u~%u -> Sensor=%u~%u ISP=%u~%u",
         caller == nullptr ? "unknown" : caller,
         originalExpoLimit.u32MinSensorGain,
         originalExpoLimit.u32MaxSensorGain,
         originalExpoLimit.u32MinISPGain,
         originalExpoLimit.u32MaxISPGain,
         kFallbackMinGain,
         kFallbackMaxSensorGain,
         kFallbackMinGain,
         kFallbackMaxIspGain);

    originalExpoLimit.u32MinSensorGain = kFallbackMinGain;
    originalExpoLimit.u32MaxSensorGain = kFallbackMaxSensorGain;
    originalExpoLimit.u32MinISPGain = kFallbackMinGain;
    originalExpoLimit.u32MaxISPGain = kFallbackMaxIspGain;
    return;
}

std::int32_t isp_tuning::SetSharpnessLevel(std::uint32_t level)
{
    constexpr std::uint32_t kSharpnessMax = 63;
#ifdef SV_ISP_SSC369G
    constexpr std::uint32_t kShootGainMax = 255;
#endif
    constexpr std::uint32_t kEdgeGainMax = 511;

    level = clipRange(level, kImageAdjustLevelMin, kImageAdjustLevelMax);
    sharpnessLevel_ = level;

    SV_LOG_INFO("bsp.iq", "SDK-ISP %s(level=%u), ispdev:%d chn:%d",
         __FUNCTION__, level, get_isp_devid(), get_isp_chnid());

    // 每次都从初始化时读取的原始值开始计算。因此 0 档会完整恢复默认
    // tuning，多次设置不同档位也不会在上一次计算结果上继续累加。
    MI_ISP_IQ_SharpnessType_t temp {};
    MI_ISP_IQ_SharpnessExType_t temp_ex {};
    std::memcpy(&temp, &originalSharpness, sizeof(temp));
    std::memcpy(&temp_ex, &originalSharpnessEx, sizeof(temp_ex));

    for (int i = 0; i < MI_ISP_AUTO_NUM; ++i)
    {
        for (int j = 0; j < SHARPNESS_FREQ_NUM; ++j)
        {
            const std::uint32_t default_ud =
                originalSharpness.stAuto.stParaAPI[i].u8SharpnessUD[j];
            const std::uint32_t default_d =
                originalSharpness.stAuto.stParaAPI[i].u8SharpnessD[j];
            temp.stAuto.stParaAPI[i].u8SharpnessUD[j] =
                static_cast<std::uint8_t>(interpolateDefaultToMax(
                    default_ud, kSharpnessMax, level));
            temp.stAuto.stParaAPI[i].u8SharpnessD[j] =
                static_cast<std::uint8_t>(interpolateDefaultToMax(
                    default_d, kSharpnessMax, level));
        }

#ifdef SV_ISP_SSC379G
        const std::uint32_t default_edge_gain =
            originalSharpness.stAuto.stParaAPI[i].u16EdgeGain;
        temp.stAuto.stParaAPI[i].u16EdgeGain =
            static_cast<std::uint16_t>(interpolateDefaultToMax(
                default_edge_gain, kEdgeGainMax, level));
#endif

#ifdef SV_ISP_SSC369G
        const std::uint32_t default_over_shoot =
            originalSharpnessEx.stAuto.stParaAPI[i].u8OverShootGain;
        const std::uint32_t default_under_shoot =
            originalSharpnessEx.stAuto.stParaAPI[i].u8UnderShootGain;
        temp_ex.stAuto.stParaAPI[i].u8OverShootGain =
            static_cast<std::uint8_t>(interpolateDefaultToMax(
                default_over_shoot, kShootGainMax, level));
        temp_ex.stAuto.stParaAPI[i].u8UnderShootGain =
            static_cast<std::uint8_t>(interpolateDefaultToMax(
                default_under_shoot, kShootGainMax, level));
#endif

        const std::uint32_t default_ex_edge_gain =
            originalSharpnessEx.stAuto.stParaAPI[i].u16EdgeGain;
        temp_ex.stAuto.stParaAPI[i].u16EdgeGain =
            static_cast<std::uint16_t>(interpolateDefaultToMax(
                default_ex_edge_gain, kEdgeGainMax, level));
    }

    for (int j = 0; j < SHARPNESS_FREQ_NUM; ++j)
    {
        const std::uint32_t default_ud =
            originalSharpness.stManual.stParaAPI.u8SharpnessUD[j];
        const std::uint32_t default_d =
            originalSharpness.stManual.stParaAPI.u8SharpnessD[j];
        temp.stManual.stParaAPI.u8SharpnessUD[j] =
            static_cast<std::uint8_t>(interpolateDefaultToMax(
                default_ud, kSharpnessMax, level));
        temp.stManual.stParaAPI.u8SharpnessD[j] =
            static_cast<std::uint8_t>(interpolateDefaultToMax(
                default_d, kSharpnessMax, level));
    }

#ifdef SV_ISP_SSC379G
    const std::uint32_t default_manual_edge_gain =
        originalSharpness.stManual.stParaAPI.u16EdgeGain;
    temp.stManual.stParaAPI.u16EdgeGain =
        static_cast<std::uint16_t>(interpolateDefaultToMax(
            default_manual_edge_gain, kEdgeGainMax, level));
#endif

#ifdef SV_ISP_SSC369G
    const std::uint32_t default_manual_over_shoot =
        originalSharpnessEx.stManual.stParaAPI.u8OverShootGain;
    const std::uint32_t default_manual_under_shoot =
        originalSharpnessEx.stManual.stParaAPI.u8UnderShootGain;
    temp_ex.stManual.stParaAPI.u8OverShootGain =
        static_cast<std::uint8_t>(interpolateDefaultToMax(
            default_manual_over_shoot, kShootGainMax, level));
    temp_ex.stManual.stParaAPI.u8UnderShootGain =
        static_cast<std::uint8_t>(interpolateDefaultToMax(
            default_manual_under_shoot, kShootGainMax, level));
#endif

    const std::uint32_t default_manual_ex_edge_gain =
        originalSharpnessEx.stManual.stParaAPI.u16EdgeGain;
    temp_ex.stManual.stParaAPI.u16EdgeGain =
        static_cast<std::uint16_t>(interpolateDefaultToMax(
            default_manual_ex_edge_gain, kEdgeGainMax, level));

    SV_RETURN_STATUS_IF_ERROR("bsp.iq", MI_ISP_IQ_SetSharpness(get_isp_devid(),
                                            get_isp_chnid(),
                                            &temp));
    SV_RETURN_STATUS_IF_ERROR("bsp.iq", MI_ISP_IQ_SetShpEx(get_isp_devid(),
                                        get_isp_chnid(),
                                        &temp_ex));
    return 0;
}

std::int32_t isp_tuning::ApplySlowMotionIqProfile()
{
    std::lock_guard<std::mutex> lock(slowMotionIqMutex_);
    if (slowMotionIqProfileActive_)
    {
        return MI_SUCCESS;
    }

    // 不能修改 XML/Bin：这些配置同时服务普通模式。进入 SLD 前读取当前
    // runtime IQ，退出时逐项写回，因此不同滤镜、模组和用户调参都能保持。
    SlowMotionIqSnapshot snapshot {};
    MI_S32 ret = MI_ISP_IQ_GetDemosaic(get_isp_devid(), get_isp_chnid(),
                                        &snapshot.demosaic);
    if (ret != MI_SUCCESS)
    {
        SV_LOG_ERROR("bsp.iq", "SDK-ISP GetDemosaic for SLD failed: %#x", ret);
        return ret;
    }
    ret = MI_ISP_IQ_GetFalseColor(get_isp_devid(), get_isp_chnid(),
                                   &snapshot.falseColor);
    if (ret != MI_SUCCESS)
    {
        SV_LOG_ERROR("bsp.iq", "SDK-ISP GetFalseColor for SLD failed: %#x", ret);
        return ret;
    }
    ret = MI_ISP_IQ_GetSharpness(get_isp_devid(), get_isp_chnid(),
                                  &snapshot.sharpness);
    if (ret != MI_SUCCESS)
    {
        SV_LOG_ERROR("bsp.iq", "SDK-ISP GetSharpness for SLD failed: %#x", ret);
        return ret;
    }
    ret = MI_ISP_IQ_GetShpEx(get_isp_devid(), get_isp_chnid(),
                              &snapshot.sharpnessEx);
    if (ret != MI_SUCCESS)
    {
        SV_LOG_ERROR("bsp.iq", "SDK-ISP GetShpEx for SLD failed: %#x", ret);
        return ret;
    }

    MI_ISP_IQ_DemosaicType_t demosaic = snapshot.demosaic;
    MI_ISP_IQ_FalseColorType_t false_color = snapshot.falseColor;
    MI_ISP_IQ_SharpnessType_t sharpness = snapshot.sharpness;
    MI_ISP_IQ_SharpnessExType_t sharpness_ex = snapshot.sharpnessEx;

    // 保留当前 Bin 的 Demosaic Auto 表，只打开模块，避免把 LH/TS 的
    // 模组差异和 ISO 表硬编码到 SLD 流程中。
    demosaic.bEnable = E_SS_IQ_TRUE;

    // Demosaic 先改善 Bayer 边缘重建；FalseColor 再抑制高频彩色伪影。
    // 保持为手动固定档位，避免在 120 fps 下随 Auto 表跳变而造成画面不稳定。
    false_color.bEnable = E_SS_IQ_TRUE;
    false_color.enOpType = E_SS_IQ_OP_TYP_MANUAL;
    false_color.stManual.stParaAPI.u8ColorSpaceSel = 0;
    false_color.stManual.stParaAPI.u8Preserve = 2;
    false_color.stManual.stParaAPI.u8Strength = kSlowMotionFalseColorStrength;

    // 降低边缘增强，避免将原始插值伪影再次强化成可见锯齿。
    reduceSlowMotionSharpness(sharpness, sharpness_ex);

    // 在任何 Set 前标记并保存快照。若后续任一模块下发失败，统一走
    // RestoreSlowMotionIqProfileLocked 回滚已成功写入的前置模块。
    slowMotionIqSnapshot_ = snapshot;
    slowMotionIqProfileActive_ = true;

    ret = MI_ISP_IQ_SetDemosaic(get_isp_devid(), get_isp_chnid(), &demosaic);
    if (ret == MI_SUCCESS)
    {
        ret = MI_ISP_IQ_SetFalseColor(get_isp_devid(), get_isp_chnid(), &false_color);
    }
    if (ret == MI_SUCCESS)
    {
        ret = MI_ISP_IQ_SetSharpness(get_isp_devid(), get_isp_chnid(), &sharpness);
    }
    if (ret == MI_SUCCESS)
    {
        ret = MI_ISP_IQ_SetShpEx(get_isp_devid(), get_isp_chnid(), &sharpness_ex);
    }
    if (ret != MI_SUCCESS)
    {
        SV_LOG_ERROR("bsp.iq", "SDK-ISP apply SLD IQ profile failed: %#x", ret);
        const std::int32_t restore_ret = RestoreSlowMotionIqProfileLocked();
        if (restore_ret != MI_SUCCESS)
        {
            SV_LOG_ERROR("bsp.iq", "SDK-ISP restore SLD IQ profile after apply failure failed: %#x",
                 restore_ret);
        }
        return ret;
    }

    SV_LOG_INFO("bsp.iq", "SDK-ISP applied SLD IQ profile, dev:%d chn:%d", get_isp_devid(),
         get_isp_chnid());
    return MI_SUCCESS;
}

std::int32_t isp_tuning::RestoreSlowMotionIqProfile()
{
    std::lock_guard<std::mutex> lock(slowMotionIqMutex_);
    return RestoreSlowMotionIqProfileLocked();
}

std::int32_t isp_tuning::RestoreSlowMotionIqProfileLocked()
{
    if (!slowMotionIqProfileActive_)
    {
        return MI_SUCCESS;
    }

    // 即使其中一项恢复失败，也继续恢复其余模块，尽量让普通预览回到进入
    // SLD 前的状态；保留首个错误用于上层日志和问题定位。
    MI_S32 first_error = MI_SUCCESS;
    MI_S32 ret = MI_ISP_IQ_SetDemosaic(get_isp_devid(), get_isp_chnid(),
                                        &slowMotionIqSnapshot_.demosaic);
    if (ret != MI_SUCCESS)
    {
        first_error = ret;
    }
    ret = MI_ISP_IQ_SetFalseColor(get_isp_devid(), get_isp_chnid(),
                                   &slowMotionIqSnapshot_.falseColor);
    if (ret != MI_SUCCESS && first_error == MI_SUCCESS)
    {
        first_error = ret;
    }
    ret = MI_ISP_IQ_SetSharpness(get_isp_devid(), get_isp_chnid(),
                                  &slowMotionIqSnapshot_.sharpness);
    if (ret != MI_SUCCESS && first_error == MI_SUCCESS)
    {
        first_error = ret;
    }
    ret = MI_ISP_IQ_SetShpEx(get_isp_devid(), get_isp_chnid(),
                              &slowMotionIqSnapshot_.sharpnessEx);
    if (ret != MI_SUCCESS && first_error == MI_SUCCESS)
    {
        first_error = ret;
    }

    if (first_error == MI_SUCCESS)
    {
        slowMotionIqProfileActive_ = false;
        SV_LOG_INFO("bsp.iq", "SDK-ISP restored SLD IQ profile, dev:%d chn:%d", get_isp_devid(),
             get_isp_chnid());
    }
    return first_error;
}

std::int32_t isp_tuning::SetDenoise2DLevelInternal(std::uint32_t level)
{
    constexpr std::uint32_t kDespikeMax = 15;
#ifdef SV_ISP_SSC369G
    constexpr std::uint32_t kNrLumaMax = 63;
#endif
    constexpr std::uint32_t kNrLumaAdvMax = 256;

    level = clipRange(level, kImageAdjustLevelMin, kImageAdjustLevelMax);

    SV_LOG_INFO("bsp.iq", "SDK-ISP %s(level=%u), ispdev:%d chn:%d",
         __FUNCTION__, level, get_isp_devid(), get_isp_chnid());

    // 每次都根据初始化快照重新生成全部参数：0 档恢复 IQ Bin 原始参数，
    // 1~5 档从各成员自己的默认值逐档增加到该成员的平台最大值。
    MI_ISP_IQ_NrDespikeType_t temp_nr_despike {};
#ifdef SV_ISP_SSC369G
    MI_ISP_IQ_NrLumaType_t temp_nr_luma {};
#endif
    MI_ISP_IQ_NrLumaAdvType_t temp_nr_luma_adv {};
    std::memcpy(&temp_nr_despike, &originalNrDespike, sizeof(temp_nr_despike));
#ifdef SV_ISP_SSC369G
    std::memcpy(&temp_nr_luma, &originalNrLuma, sizeof(temp_nr_luma));
#endif
    std::memcpy(&temp_nr_luma_adv,
                &originalNrLumaAdv,
                sizeof(temp_nr_luma_adv));

    for (int i = 0; i < MI_ISP_AUTO_NUM; ++i)
    {
        const std::uint32_t default_blend_ratio =
            originalNrDespike.stAuto.stParaAPI[i].u8BlendRatio;
        temp_nr_despike.stAuto.stParaAPI[i].u8BlendRatio =
            static_cast<std::uint8_t>(interpolateDefaultToMax(
                default_blend_ratio, kDespikeMax, level));

#ifdef SV_ISP_SSC369G
        const std::uint32_t default_luma_strength =
            originalNrLuma.stAuto.stParaAPI[i].u8Strength;
        temp_nr_luma.stAuto.stParaAPI[i].u8Strength =
            static_cast<std::uint8_t>(interpolateDefaultToMax(
                default_luma_strength, kNrLumaMax, level));
#endif

        for (int j = 0; j < 2; ++j)
        {
            const std::uint32_t default_luma_adv_strength =
                originalNrLumaAdv.stAuto.stParaAPI[i].u16Strength[j];
            temp_nr_luma_adv.stAuto.stParaAPI[i].u16Strength[j] =
                static_cast<std::uint16_t>(interpolateDefaultToMax(
                    default_luma_adv_strength, kNrLumaAdvMax, level));
        }
    }

    const std::uint32_t default_manual_blend_ratio =
        originalNrDespike.stManual.stParaAPI.u8BlendRatio;
    temp_nr_despike.stManual.stParaAPI.u8BlendRatio =
        static_cast<std::uint8_t>(interpolateDefaultToMax(
            default_manual_blend_ratio, kDespikeMax, level));

#ifdef SV_ISP_SSC369G
    const std::uint32_t default_manual_luma_strength =
        originalNrLuma.stManual.stParaAPI.u8Strength;
    temp_nr_luma.stManual.stParaAPI.u8Strength =
        static_cast<std::uint8_t>(interpolateDefaultToMax(
            default_manual_luma_strength, kNrLumaMax, level));
#endif

    for (int j = 0; j < 2; ++j)
    {
        const std::uint32_t default_manual_luma_adv_strength =
            originalNrLumaAdv.stManual.stParaAPI.u16Strength[j];
        temp_nr_luma_adv.stManual.stParaAPI.u16Strength[j] =
            static_cast<std::uint16_t>(interpolateDefaultToMax(
                default_manual_luma_adv_strength,
                kNrLumaAdvMax,
                level));
    }

    SV_RETURN_STATUS_IF_ERROR("bsp.iq", MI_ISP_IQ_SetNrDeSpike(get_isp_devid(),
                                            get_isp_chnid(),
                                            &temp_nr_despike));
#ifdef SV_ISP_SSC369G
    SV_RETURN_STATUS_IF_ERROR("bsp.iq", MI_ISP_IQ_SetNrLuma(get_isp_devid(),
                                         get_isp_chnid(),
                                         &temp_nr_luma));
#endif
    SV_RETURN_STATUS_IF_ERROR("bsp.iq", MI_ISP_IQ_SetNrLumaAdv(get_isp_devid(),
                                            get_isp_chnid(),
                                            &temp_nr_luma_adv));
    return 0;
}

std::int32_t isp_tuning::SetExposureTimeAndGainRangeInternal(
    std::uint32_t minTime,
    std::uint32_t maxTime,
    std::uint32_t minGain,
    std::uint32_t maxGain)
{
    if (minTime > maxTime)
    {
        SV_LOG_ERROR("bsp.iq", "SDK-ISP %s(minTime %u cannot greater than maxTime %u)",
             __FUNCTION__, minTime, maxTime);
        return -1;
    }

    const AutoGainProfile *profile = findAutoGainProfile(minGain, maxGain);
    if (profile == nullptr)
    {
        SV_LOG_ERROR("bsp.iq", "SDK-ISP %s unsupported auto ISO range %u~%u",
             __FUNCTION__, minGain, maxGain);
        return -1;
    }

    const std::uint32_t total_max_gain = uiGainToTotalGain(profile->maxUiGain);

    SV_LOG_INFO("bsp.iq", "SDK-ISP %s(ui_gain=%u~%u, total_max_gain=%u, max_sensor_gain=%u, max_isp_gain=%u, points=%u)",
         __FUNCTION__, minGain, maxGain, total_max_gain,
         profile->maxSensorGain, profile->maxIspGain, profile->numPoints);

    MI_ISP_AE_ExpoTableType_t exposure_table {};
    SV_RETURN_STATUS_IF_ERROR("bsp.iq", MI_ISP_AE_GetPlainLongExpoTable(get_isp_devid(),
                                                      get_isp_chnid(),
                                                      &exposure_table));
    if (profile->numPoints == 0 ||
        profile->numPoints > MI_ISP_AE_LUT_16)
    {
        SV_LOG_ERROR("bsp.iq", "SDK-ISP %s invalid auto profile points=%u",
             __FUNCTION__, profile->numPoints);
        return -1;
    }

    exposure_table.u32NumPoints = profile->numPoints;
    for (std::uint32_t i = 0; i < exposure_table.u32NumPoints; ++i)
    {
        std::uint32_t &shutter = exposure_table.stExpoTbl[i].u32Shutter;
        if (shutter < minTime)
        {
            shutter = minTime;
        }
        else if (shutter > maxTime)
        {
            shutter = maxTime;
        }
    }

    const std::uint32_t last_index = exposure_table.u32NumPoints - 1;
    exposure_table.stExpoTbl[last_index].u32TotalGain = total_max_gain;
    exposure_table.stExpoTbl[last_index].u32SensorGain = profile->maxSensorGain;
    SV_RETURN_STATUS_IF_ERROR("bsp.iq", MI_ISP_AE_SetPlainLongExpoTable(get_isp_devid(),
                                                      get_isp_chnid(),
                                                      &exposure_table));

    // The ISP derives exposure limits from the table when it is loaded, so
    // apply the UI-selected gain limit after the table to make it final.
    SV_RETURN_STATUS_IF_ERROR("bsp.iq", SetExposureLimitMaxGain(profile->maxSensorGain,
                                              profile->maxIspGain));
    return 0;
}

std::int32_t isp_tuning::SetExposureCompensationLevelInternal(std::uint32_t level)
{
    const std::uint32_t minLevel = 0;
    const std::uint32_t maxLevel = 255;

    // pocket 当前平台需要更大的 EV 上限范围
    const std::int32_t clipMin = -20;
    const std::int32_t clipMax = 30;

    level = clipRange(level, minLevel, maxLevel);
    exposureCompensationLevel_ = level;

    MI_ISP_AE_EvCompType_t temp {};
    const std::int32_t ev = static_cast<std::int32_t>(
        normalize(level, minLevel, maxLevel, 0, clipMax - clipMin)) + clipMin;
    temp.s32EV = ev;
    temp.u32Grad = 10;

    lastExposureFollowCompensationLevel = level;

    if (exposureMode_ == EXPOSURE_MODE_FOLLOW)
    {
        SV_RETURN_STATUS_IF_ERROR("bsp.iq", SetExposureFollowInfoInternal(lastFollowInfoShutter,
                                                       lastFollowInfoGain,
                                                       lastFollowInfoFnumber));
    }
    else
    {
        SV_RETURN_STATUS_IF_ERROR("bsp.iq", MI_ISP_AE_SetEvComp(get_isp_devid(), get_isp_chnid(), &temp));
    }
    return 0;
}

} // namespace bsp_308g
// SX_MP_PORT_END: from base f10aa15aaa9abd813af4ec7b8026010aca4d7929

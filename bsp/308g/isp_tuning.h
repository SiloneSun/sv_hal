// SX_MP_PORT_BEGIN: from base f10aa15aaa9abd813af4ec7b8026010aca4d7929, author wuguolin <wuguolin@seevision.cn>, local snapshot of sv_stream_demo/camera/isptune/sv_isp_pocket.h
#ifndef BSP_308G_ISP_TUNING_H
#define BSP_308G_ISP_TUNING_H

#include <memory>
#include <string>
#include <vector>

#include "sv_isp.h"

namespace bsp_308g {

class isp_tuning : public sv::sv_isp
{
public:
    static std::shared_ptr<isp_tuning> get_instance(std::string strname,
                                                       int ispid,
                                                       std::vector<uint32_t> sensorid,
                                                       std::string str_iq_bin_file = "",
                                                       std::string str_iq_calibre_file = "",
                                                       bool mirror = false,
                                                       bool flip = false,
                                                       isp_rotate rotate = rotate_none);

    ~isp_tuning() override = default;

    std::int32_t SetAntibandingMode(AntibandingMode_e mode) override;

    // Override existing sv_isp_iq virtual APIs for Pocket-specific gain units.
    // These are not new interfaces: callers still use sv_isp_iq_iface and are
    // dispatched here through the existing virtual function mechanism.
    std::int32_t GetCurrentExposureTimeAndGain(std::uint32_t &time,
                                               std::uint32_t &gain) override;
    std::int32_t SetExposureMode(ExposureMode_e mode) override;
    std::int32_t SetExposureGainRange(std::uint32_t minGain,
                                      std::uint32_t maxGain) override;
    std::int32_t SetManualExposureGain(std::uint32_t gain) override;

    // Pocket UI 使用 0~5 档：0 档恢复 IQ Bin 默认值，1~5 档将各锐度成员
    // 从其默认值逐档增加到平台允许的最大值。
    std::int32_t SetSharpnessLevel(std::uint32_t level) override;

    std::int32_t ApplySlowMotionIqProfile();
    std::int32_t RestoreSlowMotionIqProfile();

protected:
    isp_tuning(std::string strname,
                  std::shared_ptr<sv::sv_isp_dev> dev,
                  int ispid,
                  std::vector<uint32_t> sensorid,
                  bool mirror,
                  bool flip,
                  isp_rotate rotate);

    std::int32_t SetExposureCompensationLevelInternal(std::uint32_t level) override;
    // Auto增益范围更新Exposure Limit，并同步AE曝光表的快门边界和最后一个增益点。
    std::int32_t SetExposureTimeAndGainRangeInternal(std::uint32_t minTime,
                                                     std::uint32_t maxTime,
                                                     std::uint32_t minGain,
                                                     std::uint32_t maxGain) override;

    // 由已有的 SetDenoise2DLevel/Mode 接口虚调用；Pocket 将参数解释为
    // 0~5 档，而不是基类通用的 0~255 范围。
    std::int32_t SetDenoise2DLevelInternal(std::uint32_t level) override;

    // 只修改当前 Exposure Limit 的最大增益，其它字段保持不变。
    std::int32_t SetExposureLimitMaxGain(std::uint32_t maxSensorGain,
                                         std::uint32_t maxIspGain);
    void sanitizeOriginalExposureLimit(const char *caller);

    // SLD profile 仅是临时 runtime 覆盖：进入时保存完整结构，退出时原样恢复，
    // 不能以固定默认值恢复，否则会覆盖当前 Bin 或用户在普通模式下的设置。
    struct SlowMotionIqSnapshot
    {
        MI_ISP_IQ_DemosaicType_t demosaic {};
        MI_ISP_IQ_FalseColorType_t falseColor {};
        MI_ISP_IQ_SharpnessType_t sharpness {};
        MI_ISP_IQ_SharpnessExType_t sharpnessEx {};
    };

    std::int32_t RestoreSlowMotionIqProfileLocked();

    std::mutex slowMotionIqMutex_;
    bool slowMotionIqProfileActive_ {false};
    SlowMotionIqSnapshot slowMotionIqSnapshot_ {};
};

} // namespace bsp_308g

#endif
// SX_MP_PORT_END: from base f10aa15aaa9abd813af4ec7b8026010aca4d7929

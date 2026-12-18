#ifndef HAL_VENC_H
#define HAL_VENC_H

#include "hal_base_node.h"
#include <mutex>
#include <vector>

namespace hal {

enum class video_codec : std::uint32_t {
    UNKNOWN = 0,
    H264,
    H265,
    MJPEG
};

enum class rate_control_mode : std::uint32_t {
    UNKNOWN = 0,
    CBR
};

// 编码参数描述；平台默认值由 hal_venc 构造时提供，app 可查询后修改。
struct venc_config {
    video_codec codec = video_codec::UNKNOWN;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t fps_num = 0;
    std::uint32_t fps_den = 0;
    rate_control_mode rate_control = rate_control_mode::UNKNOWN;
    std::uint32_t bitrate_bps = 0; // bit/s，不是 byte/s 或 kbit/s。
    std::uint32_t gop_frames = 0; // H.264/H.265 的 GOP 帧数；MJPEG 不使用此字段。
};

// 离散编码规格：本表是编码节点提供的候选项，不保证整条相机链路可用。
struct venc_profile {
    video_codec codec = video_codec::UNKNOWN;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t fps_num = 0;
    std::uint32_t fps_den = 0;
    std::uint32_t recommended_bitrate_bps = 0; // bit/s，非 sv_venc 的 kbps 参数。
};

class hal_venc : public node {
public:
    ~hal_venc() override = default;
    // 创建后即可查询，不申请硬件；成功替换列表，失败保持输出不变。
    // App 还须按 Sensor 实际比例、SCL 能力和资源占用筛选，不能直接认为
    // 候选中的最大项就是当前链路可用的最大项。set_config 仍独立校验。
    virtual std::int32_t get_supported_profiles(std::vector<venc_profile>&) const
    { return CONTROL_UNSUPPORTED; }

    // stop 成功须停止接收新图像，并等待正在向下游交付码流的回调结束；
    // 返回后不得继续向下游送数据。pipeline 随后才停止码流文件节点。
    // stop 保留准备资源；失败须反馈，允许重试清理，不得假报停止成功。
    // 此契约不默认保证硬件内每张已接收图像均完成编码并输出：
    // 硬件剩余码流的取尽能力及边界须由 adaptor 按 SDK 语义实现、验证。
    // 在 init 前设置；运行中不允许修改。实现须校验平台支持情况，
    // 在连接/启动阶段确认与实际输入兼容，不能仅保存参数就报告可用。
    // 不支持的编码/码率控制组合返回 UNSUPPORTED，不得静默替换配置。
    // 成功后调用 update_config 保存已接受值；失败保持原配置。
    virtual std::int32_t set_config(const venc_config& config) = 0;
    // 运行中请求后续关键帧；成功仅表示请求被转发，不证明已产生IDR。
    virtual std::int32_t request_keyframe() { return CONTROL_UNSUPPORTED; }
    // 创建后可查询默认值；set_config 成功后查询最后一次接受的配置。
    // 返回副本，不向 app 暴露内部配置的可修改引用。
    std::int32_t get_config(venc_config& config) const
    {
        std::lock_guard<std::mutex> lock(m_config_mutex);
        config = m_config;
        return CONTROL_OK;
    }

protected:
    // 首版默认参数；adaptor 可传入 BSP 对应默认值，不要求所有平台一致。
    // 默认值仍须由具体实现校验，不代表平台已经支持该组合。
    hal_venc(std::uint32_t inputs, std::uint32_t outputs,
             const venc_config& defaults = venc_config{
                 video_codec::H264, 3840, 2160, 30, 1,
                 rate_control_mode::CBR, 20000000, 30})
        : node(inputs, outputs), m_config(defaults) {}

    // adaptor 仅在配置校验/应用成功后调用；失败不得覆盖当前配置。
    // 此锁只保护配置快照，硬件配置与生命周期互斥仍由具体实现负责。
    void update_config(const venc_config& config)
    {
        std::lock_guard<std::mutex> lock(m_config_mutex);
        m_config = config;
        return;
    }

private:
    mutable std::mutex m_config_mutex;
    venc_config m_config;
};

}
#endif

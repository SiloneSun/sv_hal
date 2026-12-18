#ifndef BSP_308G_PREVIEW_ISP_H
#define BSP_308G_PREVIEW_ISP_H

#include "isp_tuning.h"
#include <thread>

namespace bsp_308g {

// 仅维护 ISP 资源及 IQ 线程；输入绑定由上游 adaptor 在 start 时执行。
// 控制操作由调用线程串行执行，不改变公共 sv_element。
class preview_isp final : public isp_tuning {
public:
    static std::shared_ptr<preview_isp> create(const std::string& name, int device,
        const std::vector<std::uint32_t>& sensors, const std::string& iq_file,
        isp_rotate rotate);
    ~preview_isp() override;

    // 独立于原IQ缓存：直接读取/写入当前平台曝光，控制线程串行调用。
    int query_exposure(bool& automatic, std::uint32_t& us);
    int set_auto_exposure(bool automatic);
    int set_exposure_time(std::uint32_t us);
    bool start() override;
    bool stop() override;

private:
    preview_isp(const std::string& name, std::shared_ptr<sv::sv_isp_dev> device,
                int device_id, const std::vector<std::uint32_t>& sensors, isp_rotate rotate);
    // 原类的私有加载线程无法重试；本地持有线程，stop 等待后再允许 start。
    std::thread m_iq_thread;
};

}
#endif

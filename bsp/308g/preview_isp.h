#ifndef BSP_308G_PREVIEW_ISP_H
#define BSP_308G_PREVIEW_ISP_H

#include "sv_isp_pocket.h"
#include <thread>

namespace bsp_308g {

// 保留 sv_element 的逻辑连接和媒体信息更新，只延迟输入的 MI 硬件绑定。
// 控制操作由调用线程串行执行，不改变原 sv_element / sv_isp_pocket。
class preview_isp final : public sv_isp_pocket {
public:
    static std::shared_ptr<preview_isp> create(const std::string& name, int device,
        const std::vector<std::uint32_t>& sensors, const std::string& iq_file,
        isp_rotate rotate);
    ~preview_isp() override;

    bool enable_input();
    bool disable_input();
    bool start() override;
    bool stop() override;

protected:
    bool connect_up(std::shared_ptr<sv::sv_port_out> up,
                    std::shared_ptr<sv::sv_port_in> down, MI_SYS_BindType_e type) override;
    bool disconnect_up(std::shared_ptr<sv::sv_port_out> up,
                       std::shared_ptr<sv::sv_port_in> down, MI_SYS_BindType_e type) override;

private:
    preview_isp(const std::string& name, std::shared_ptr<sv::sv_isp_dev> device,
                int device_id, const std::vector<std::uint32_t>& sensors, isp_rotate rotate);
    // 不能持有自身输入口的强引用，避免间接延长 BSP 对象的生命周期。
    std::weak_ptr<sv::sv_port_out> m_upstream;
    std::weak_ptr<sv::sv_port_in> m_input;
    MI_SYS_BindType_e m_bind_type = E_MI_SYS_BIND_TYPE_REALTIME;
    bool m_input_enabled = false;
    bool m_restore_vif_output = false;
    // 原类的私有加载线程无法重试；本地持有线程，stop 等待后再允许 start。
    std::thread m_iq_thread;
};

}
#endif

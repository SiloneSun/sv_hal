#include "preview_isp.h"
#include "mi_vif.h"
#include <utility>

namespace bsp_308g {

std::shared_ptr<preview_isp> preview_isp::create(const std::string& name, int device,
    const std::vector<std::uint32_t>& sensors, const std::string& iq_file, isp_rotate rotate)
{
    // 与原工厂共用设备创建锁、通道分配及 IQ 路径记录方式。
    std::lock_guard<std::mutex> lock(g_mtx);
    auto dev = sv::sv_isp_dev::get_instance(device);
    if (!dev) { return nullptr; }
    auto value = std::shared_ptr<preview_isp>(new preview_isp(name, dev, device, sensors, rotate));
    if (value->get_chnid() == sv::MAX_ISP_CHN_COUNT || !value->init()) { return nullptr; }
    value->record_bin_file(iq_file, "");
    return value;
}

preview_isp::preview_isp(const std::string& name, std::shared_ptr<sv::sv_isp_dev> device,
                         int device_id, const std::vector<std::uint32_t>& sensors,
                         isp_rotate rotate)
    : sv_isp_pocket(name, std::move(device), device_id, sensors, false, false, rotate) {}

preview_isp::~preview_isp()
{
    if (!disable_input()) { LOGD("308G ISP: input unbind failed during destruction"); }
    stop();
}

bool preview_isp::connect_up(std::shared_ptr<sv::sv_port_out> up,
                            std::shared_ptr<sv::sv_port_in> down, MI_SYS_BindType_e type)
{
    if (!up || !down || m_input_enabled || !m_input.expired()) { return false; }
    m_upstream = up;
    m_input = down;
    m_bind_type = type;
    m_restore_vif_output = false;
    // complete_connect 仍更新端口关系、fps 和 ISP 媒体信息，但不调用 MI bind。
    LOGD("308G ISP: input prepared, hardware bind deferred");
    return true;
}

bool preview_isp::enable_input()
{
    if (m_input_enabled) { return true; }
    auto up = m_upstream.lock();
    auto down = m_input.lock();
    if (!up || !down || down->m_connect_port.lock() != up) { return false; }
    // 上次 Sensor stop 禁用了实际输出口，但保留了 sv 的逻辑端口。
    // 重新绑定前确保 VIF 输出已使能；此时仍在 startPreview 内，尚无输入绑定。
    const auto owner = up->get_owner();
    if (m_restore_vif_output && owner->get_module_id() == E_MI_MODULE_ID_VIF) {
        if (MI_VIF_EnableOutputPort(owner->get_devid(), up->get_port_id()) != MI_SUCCESS) {
            LOGD("308G ISP: failed to enable upstream VIF output before bind");
            return false;
        }
        m_restore_vif_output = false;
    }
    if (!sv::sv_element::connect_up(up, down, m_bind_type)) { return false; }
    m_input_enabled = true;
    LOGD("308G ISP: input hardware bind enabled");
    return true;
}

bool preview_isp::disable_input()
{
    if (!m_input_enabled) { return true; }
    auto up = m_upstream.lock();
    auto down = m_input.lock();
    if (!up || !down || !sv::sv_element::disconnect_up(up, down, m_bind_type)) {
        return false;
    }
    m_input_enabled = false;
    LOGD("308G ISP: input hardware bind disabled");
    return true;
}

bool preview_isp::start()
{
    if (m_started) { return true; }
    if (!m_input_enabled || m_iq_thread.joinable()) { return false; }
    if (!m_binLoad.load()) {
        m_loadbin_thread_started.store(true);
        try {
            m_iq_thread = std::thread([this] {
                try { thread_load_bin(); }
                catch (...) {
                    m_loadbin_thread_started.store(false);
                    LOGD("308G ISP: IQ loading failed with an exception");
                }
                return;
            });
        } catch (...) {
            m_loadbin_thread_started.store(false);
            LOGD("308G ISP: failed to create IQ thread");
            return false;
        }
    }
    // 不调用 sv_isp::start，避免启动原类不能在 stop 时回收的私有线程。
    return sv::sv_element::start();
}

bool preview_isp::stop()
{
    // pipeline 已先停止 Sensor。首次 prepare 后的 stop 不需要恢复输出。
    if (m_started) { m_restore_vif_output = true; }
    // 等待原 IQ 加载/校准过程结束，不能在其运行时重试或销毁资源。
    if (m_iq_thread.joinable()) { m_iq_thread.join(); }
    return sv::sv_element::stop();
}

bool preview_isp::disconnect_up(std::shared_ptr<sv::sv_port_out> up,
                               std::shared_ptr<sv::sv_port_in> down, MI_SYS_BindType_e type)
{
    if (m_upstream.lock() != up || m_input.lock() != down || type != m_bind_type ||
        !disable_input()) { return false; }
    m_upstream.reset();
    m_input.reset();
    return true;
}

}

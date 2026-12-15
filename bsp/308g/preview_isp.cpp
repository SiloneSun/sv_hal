#include "utils/logging.h"
#include "preview_isp.h"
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
    : isp_tuning(name, std::move(device), device_id, sensors, false, false, rotate) {}

preview_isp::~preview_isp()
{
    stop();
}

bool preview_isp::start()
{
    if (m_started) { return true; }
    if (m_iq_thread.joinable()) { return false; }
    if (!m_binLoad.load()) {
        m_loadbin_thread_started.store(true);
        try {
            m_iq_thread = std::thread([this] {
                try { thread_load_bin(); }
                catch (...) {
                    m_loadbin_thread_started.store(false);
                    SV_LOG_ERROR("bsp.isp", "308G ISP: IQ loading failed with an exception");
                }
                return;
            });
        } catch (...) {
            m_loadbin_thread_started.store(false);
            SV_LOG_ERROR("bsp.isp", "308G ISP: failed to create IQ thread");
            return false;
        }
    }
    // 不调用 sv_isp::start，避免启动原类不能在 stop 时回收的私有线程。
    return sv::sv_element::start();
}

bool preview_isp::stop()
{
    // 等待原 IQ 加载/校准过程结束，不能在其运行时重试或销毁资源。
    if (m_iq_thread.joinable()) { m_iq_thread.join(); }
    return sv::sv_element::stop();
}

}

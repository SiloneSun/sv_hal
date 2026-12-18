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

namespace bsp_308g {
int preview_isp::query_exposure(bool& automatic, std::uint32_t& us)
{
    MI_ISP_AE_ModeType_e mode{};
    MI_ISP_AE_ExpoInfoType_t value{};
    if (MI_ISP_AE_GetExpoMode(get_isp_devid(), get_isp_chnid(), &mode) != MI_SUCCESS ||
        MI_ISP_AE_QueryExposureInfo(get_isp_devid(), get_isp_chnid(), &value) != MI_SUCCESS) { return -1; }
    if (mode != E_SS_AE_MODE_A && mode != E_SS_AE_MODE_M) { return -1; }
    automatic = mode == E_SS_AE_MODE_A;
    us = value.stExpoValueLong.u32US;
    return 0;
}
int preview_isp::set_auto_exposure(bool automatic)
{
    // 切手动前沿用当前真实曝光及增益，避免写入IQ缓存中的旧值。
    if (!automatic) {
        MI_ISP_AE_ExpoInfoType_t value{};
        if (MI_ISP_AE_QueryExposureInfo(get_isp_devid(), get_isp_chnid(), &value) != MI_SUCCESS ||
            MI_ISP_AE_SetManualExpo(get_isp_devid(), get_isp_chnid(), &value.stExpoValueLong) != MI_SUCCESS) { return -1; }
    }
    MI_ISP_AE_ModeType_e mode = automatic ? E_SS_AE_MODE_A : E_SS_AE_MODE_M;
    return MI_ISP_AE_SetExpoMode(get_isp_devid(), get_isp_chnid(), &mode) == MI_SUCCESS ? 0 : -1;
}
int preview_isp::set_exposure_time(std::uint32_t us)
{
    MI_ISP_AE_ModeType_e mode{};
    MI_ISP_AE_ExpoValueType_t value{};
    if (MI_ISP_AE_GetExpoMode(get_isp_devid(), get_isp_chnid(), &mode) != MI_SUCCESS ||
        mode != E_SS_AE_MODE_M ||
        MI_ISP_AE_GetManualExpo(get_isp_devid(), get_isp_chnid(), &value) != MI_SUCCESS) { return -1; }
    value.u32US = us; // 保留光圈、Sensor/ISP增益。
    return MI_ISP_AE_SetManualExpo(get_isp_devid(), get_isp_chnid(), &value) == MI_SUCCESS ? 0 : -1;
}
}

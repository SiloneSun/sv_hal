#include "sv_preview_isp.h"
#include "mi_isp_cus3a_api.h"
#include <chrono>
#include <exception>
namespace see0115 {
sv_preview_isp::sv_preview_isp(const std::shared_ptr<sv::sv_isp_dev>& dev, const std::string& iq)
    : sv_isp("hal_isp", dev, 0, {0}, false, false, rotate_none), m_iq(iq)
{
    m_binLoad.store(false);
    m_loadbin_thread_started.store(false);
}
std::shared_ptr<sv_preview_isp> sv_preview_isp::create(const std::string& iq)
{
    auto dev = sv::sv_isp_dev::get_instance(0);
    if (!dev) { return nullptr; }
    auto result = std::shared_ptr<sv_preview_isp>(new sv_preview_isp(dev, iq));
    if (result->get_chnid() == sv::MAX_ISP_CHN_COUNT || !result->init()) { return nullptr; }
    return result;
}
sv_preview_isp::~sv_preview_isp() { finish_iq(); }
bool sv_preview_isp::start()
{
    if (m_started) { return true; }
    if (!sv::sv_element::start()) { return false; }
    if (m_ready.load()) { return true; }
    m_cancel.store(false); m_failed.store(false);
    try { m_iq_thread = std::thread([this] { load_iq(); return; }); }
    catch (const std::exception&) { m_failed.store(true); sv::sv_element::stop(); return false; }
    return true;
}
void sv_preview_isp::finish_iq()
{
    m_cancel.store(true);
    if (m_iq_thread.joinable()) { m_iq_thread.join(); }
    return;
}
bool sv_preview_isp::stop()
{
    finish_iq();
    return sv::sv_element::stop();
}
void sv_preview_isp::load_iq()
{
    try {
        bool loaded = false;
        // Match sv_isp's AE/AWB readiness gate, with checked vendor return values.
        for (unsigned attempt = 0; attempt < 101 && !m_cancel.load(); ++attempt) {
            CUS3A_ALGO_STATUS_t status{};
            if (CUS3A_GetAlgoStatus(static_cast<CUS3A_ISP_DEV_e>(get_devid()),
                                   static_cast<CUS3A_ISP_CH_e>(get_chnid()), &status) == MI_SUCCESS &&
                status.Ae == E_ALGO_STATUS_RUNNING && status.Awb == E_ALGO_STATUS_RUNNING &&
                MI_ISP_ApiCmdLoadBinFile(get_devid(), get_chnid(), const_cast<char*>(m_iq.c_str()), 1234) == MI_SUCCESS) {
                loaded = true; break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        if (!loaded || m_cancel.load()) { m_failed.store(true); return; }
        // The legacy thread can mark ready after failed calibration. Check the
        // actual calibration result here, then apply the original ISP defaults.
        const auto calibration = calibrateParams();
        if (calibration != 0 || m_cancel.load() || initISP() != 0 ||
            SetExposureTimeRange(100, 1000000 / 30) != 0) {
            LOGE("hal preview: ISP calibration/default setup failed, calibration=%d", calibration);
            m_failed.store(true); return;
        }
        m_binLoad.store(true);
        m_ready.store(true);
    } catch (const std::exception& error) {
        LOGE("hal preview: IQ task failed: %s", error.what());
        m_failed.store(true);
    }
    return;
}
}

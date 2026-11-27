#include "preview_session.h"
#include "sv_linux_fb.h"
#include "sv_preview_isp.h"
#include "hal/hal_status.h"
#include "sv_graph.h"
#include "sv_vif.h"
#include "sv_isp.h"
#include "sv_scl.h"
#include "sv_custom_pull_phy.h"
#include "sv_calibrate_service.h"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <thread>
#include <unistd.h>
namespace see0115 {
// sv_graph alone is a friend of sv_element. Reuse its protected single-node
// helpers, never its recursive start/stop. HAL owns the traversal order.
// Legacy helpers discard bool results; source start verifies IQ and first frame.
class element_control final : public sv::sv_graph {
public:
    element_control() : sv_graph("hal_demo_control") {}
    void start_one(const std::shared_ptr<sv::sv_element>& value) { start_inner(value); return; }
    void stop_one(const std::shared_ptr<sv::sv_element>& value) { stop_inner(value); return; }
};
namespace {
unsigned index(preview_role value) { return static_cast<unsigned>(value); }
bool any(const std::array<bool, 4>& values) { return std::any_of(values.begin(), values.end(), [](bool value) { return value; }); }
}
preview_session::preview_session() = default;
preview_session::~preview_session()
{
    stop(preview_role::sensor); stop(preview_role::isp);
    stop(preview_role::scl); stop(preview_role::linux_fb);
    release();
}
std::shared_ptr<sv::sv_element> preview_session::native(preview_role role)
{
    switch (role) {
    case preview_role::sensor: return m_vif;
    case preview_role::isp: return m_isp;
    case preview_role::scl: return m_scl;
    case preview_role::linux_fb: return m_fb;
    }
    return nullptr;
}
bool preview_session::prepare()
{
    // HAL init has no binding topology yet. Prepare dependencies explicitly here.
    m_control.reset(new element_control());
    m_vif = sv::sv_vif::get_instance("hal_vif", {0}, 0, true, 4);
    if (!m_vif || !m_vif->set_fps(30) || !m_vif->get_outport(0)->set_depth(0, 3)) { return false; }
    MI_SNR_PlaneInfo_t plane{};
    if (MI_SNR_GetPlaneInfo(0, 0, &plane) != MI_SUCCESS) { return false; }
    std::string iq;
    if (std::strcmp(reinterpret_cast<const char*>(plane.s8SensorName), "TS_GC50D1_MIPI") == 0) {
        iq = "/customer/iqfile/GC50D1_TS.bin";
    } else if (std::strcmp(reinterpret_cast<const char*>(plane.s8SensorName), "LH_GC50D1_MIPI") == 0) {
        iq = "/customer/iqfile/GC50D1.bin";
    } else { LOGE("hal preview: unsupported sensor module"); return false; }
    if (access(iq.c_str(), R_OK) != 0) { LOGE("hal preview: unreadable IQ bin %s", iq.c_str()); return false; }
    m_isp = sv_preview_isp::create(iq);
    if (!m_isp) { return false; }
    m_isp->set_calibrate_interface(sv_calibrate_service::get_instance());
    sv::sv_scl::g_hwscl[sv::sv_scl::type_dma0] = E_MI_SCL_HWSCL0;
    sv::sv_scl::g_hwscl[sv::sv_scl::type_isp_realtime0] = E_MI_SCL_HWSCL1 | E_MI_SCL_HWSCL2;
    m_scl = sv::sv_scl::get_instance("hal_scl", sv::sv_scl::type_isp_realtime0);
    if (!m_scl) { return false; }
    auto port = m_scl->get_outport(1);
    if (!port) { return false; }
    sv::sv_mediainfo media{};
    media.v.rc = {0, 0, 176, 304};
    sv::SV_RECT crop{0, 0, 0, 0};
    port->set_align_32(true);
    if (!port->set_mediainfo(media) || !port->set_depth(8, 10) ||
        !port->set_subtype(sv::subtype_yuv420) || !port->set_crop(crop)) { return false; }
    m_fb = std::make_shared<sv_linux_fb>("hal_linux_fb");
    return m_fb->open_device(m_device);
}
std::int8_t preview_session::init(preview_role role)
{
    if (m_initialized[index(role)]) { return hal::CONTROL_OK; }
    if (!any(m_initialized) && !prepare()) { release(); return hal::CONTROL_PLATFORM_ERROR; }
    m_initialized[index(role)] = true;
    return hal::CONTROL_OK;
}
std::int8_t preview_session::deinit(preview_role role)
{
    if (any(m_started) || std::any_of(m_connected.begin(), m_connected.end(), [](bool v) { return v; })) {
        return hal::CONTROL_INVALID_STATE;
    }
    m_initialized[index(role)] = false;
    if (!any(m_initialized)) { release(); }
    return hal::CONTROL_OK;
}
std::int32_t preview_session::set_output_size(std::uint32_t width, std::uint32_t height)
{
    if (any(m_initialized)) { return hal::CONTROL_INVALID_STATE; }
    // Initial board profile deliberately supports only the confirmed portrait mode.
    return width == 176 && height == 304 ? hal::CONTROL_OK : hal::CONTROL_UNSUPPORTED;
}
std::int32_t preview_session::set_device(const std::string& path)
{
    if (any(m_initialized)) { return hal::CONTROL_INVALID_STATE; }
    if (path.empty()) { return hal::CONTROL_INVALID_ARGUMENT; }
    m_device = path;
    return hal::CONTROL_OK;
}
std::int8_t preview_session::connect(preview_role from, preview_role to)
{
    const unsigned edge = index(from);
    if (edge >= 3 || index(to) != edge + 1) { return hal::CONTROL_UNSUPPORTED; }
    if (!m_initialized[edge] || !m_initialized[index(to)] || any(m_started) || m_connected[edge]) {
        return hal::CONTROL_INVALID_STATE;
    }
    if (from == preview_role::scl) {
        // Software transfer is hidden here. One pull per native upstream output.
        // Only one sink instance is supported in this first hardware profile.
        m_pull = sv::sv_custom_pull_phy::get_instance("hal_scl_port1_pull");
        if (!m_pull || !m_scl->connect_next(m_pull, 1, 0)) { m_pull.reset(); return hal::CONTROL_PLATFORM_ERROR; }
        if (!m_pull->connect_next(m_fb)) {
            m_pull->disconnect_inport(0); m_pull.reset(); return hal::CONTROL_PLATFORM_ERROR;
        }
    } else if (!native(from)->connect_next(native(to), 0, 0, E_MI_SYS_BIND_TYPE_REALTIME)) {
        return hal::CONTROL_PLATFORM_ERROR;
    }
    m_connected[edge] = true;
    return hal::CONTROL_OK;
}
std::int8_t preview_session::disconnect(preview_role from, preview_role to)
{
    const unsigned edge = index(from);
    if (edge >= 3 || index(to) != edge + 1) { return hal::CONTROL_UNSUPPORTED; }
    if (any(m_started) || !m_connected[edge]) { return hal::CONTROL_INVALID_STATE; }
    native(to)->disconnect_inport(0);
    if (native(to)->get_inport(0)->is_connected()) { return hal::CONTROL_PLATFORM_ERROR; }
    if (from == preview_role::scl) {
        m_pull->stop_and_drain();
        m_pull->disconnect_inport(0);
        if (m_pull->get_inport(0)->is_connected()) { return hal::CONTROL_PLATFORM_ERROR; }
        m_pull.reset();
    }
    m_connected[edge] = false;
    return hal::CONTROL_OK;
}
std::int8_t preview_session::start(preview_role role)
{
    const unsigned n = index(role);
    if (!m_initialized[n] || !std::all_of(m_connected.begin(), m_connected.end(), [](bool v) { return v; })) {
        return hal::CONTROL_INVALID_STATE;
    }
    if (m_started[n]) { return hal::CONTROL_OK; }
    if (role == preview_role::isp) {
        if (!m_isp->start()) { return hal::CONTROL_PLATFORM_ERROR; }
    } else { m_control->start_one(native(role)); }
    m_started[n] = true;
    if (role == preview_role::sensor) {
        const auto initial_frames = m_fb->submitted_frames();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
        while (std::chrono::steady_clock::now() < deadline) {
            if (m_fb->failed() || m_isp->failed()) { break; }
            // Do not present uncalibrated frames during startup.
            if (m_isp->ready() && !m_pull_started) {
                MI_U64 ready_pts = 0;
                if (MI_SYS_GetCurPts(0, &ready_pts) != MI_SUCCESS) { break; }
                m_fb->set_min_pts(ready_pts);
                m_control->start_one(m_pull); m_pull_started = true;
            }
            if (m_isp->ready() && m_fb->submitted_frames() > initial_frames) {
                LOGI("hal preview: IQ, calibration and framebuffer ready");
                return hal::CONTROL_OK;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        LOGE("hal preview: startup failed/timeout, ISP_ready=%d ISP_failed=%d frames=%llu",
             m_isp->ready(), m_isp->failed(),
             static_cast<unsigned long long>(m_fb->submitted_frames()));
        stop(role); // HAL rolls back previously successful nodes, not this failed node.
        return hal::CONTROL_PLATFORM_ERROR;
    }
    return hal::CONTROL_OK;
}
std::int8_t preview_session::stop(preview_role role)
{
    const unsigned n = index(role);
    if (!m_started[n]) { return hal::CONTROL_OK; }
    // Drain callbacks before touching upstream hardware or unmapping framebuffer.
    if (m_pull) { m_pull->stop_and_drain(); m_pull_started = false; }
    if (m_isp) { m_isp->finish_iq(); }
    m_control->stop_one(native(role));
    m_started[n] = false;
    return hal::CONTROL_OK;
}
void preview_session::release()
{
    if (m_pull) { m_pull->stop_and_drain(); m_pull_started = false; }
    if (m_isp) { m_isp->finish_iq(); }
    // Reverse native dependency order. Disconnect before releasing any owner.
    if (m_fb) { m_fb->disconnect_inport(0); }
    if (m_pull) { m_pull->disconnect_inport(0); }
    if (m_scl) { m_scl->disconnect_inport(0); }
    if (m_isp) { m_isp->disconnect_inport(0); }
    m_fb.reset(); m_pull.reset(); m_scl.reset(); m_isp.reset(); m_vif.reset();
    m_control.reset();
    m_connected.fill(false);
    return;
}
}

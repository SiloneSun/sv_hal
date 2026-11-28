#include "sigma_308_linux_fb.h"
#include "bsp/308g/linux_fb.h"
#include <utility>

namespace hal_adaptor {

sigma_308_linux_fb::sigma_308_linux_fb() : hal_linux_fb(1, 0) {}

sigma_308_linux_fb::~sigma_308_linux_fb()
{
    stop();
    m_bsp.reset();
}

std::int8_t sigma_308_linux_fb::init()
{
    if (m_bsp) { return hal::CONTROL_OK; }
    auto fb = std::make_shared<bsp_308g::linux_fb>("hal308_fb", "/dev/fb0");
    if (!fb->init()) { return hal::CONTROL_INVALID_STATE; }
    if (!fb->get_inport(0)) { return hal::CONTROL_INVALID_STATE; }
    m_bsp = std::move(fb);
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_linux_fb::deinit()
{
    if (m_running) { return hal::CONTROL_INVALID_STATE; }
    if (!m_bsp) { return hal::CONTROL_OK; }
    if (m_bsp->get_inport(0)->is_connected() || !m_bsp->deinit()) {
        return hal::CONTROL_INVALID_STATE;
    }
    m_bsp.reset();
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_linux_fb::start()
{
    if (m_running) { return hal::CONTROL_OK; }
    if (!m_bsp || !m_bsp->start()) { return hal::CONTROL_INVALID_STATE; }
    m_running = true;
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_linux_fb::stop()
{
    if (!m_running) { return hal::CONTROL_OK; }
    if (!m_bsp->stop()) { return hal::CONTROL_INVALID_STATE; }
    m_running = false;
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_linux_fb::start_with(sigma_308_element_control&)
{
    // 新 BSP 的 start/stop 已公开，不需要借助 sv_graph 的访问权限。
    return start();
}

std::int8_t sigma_308_linux_fb::stop_with(sigma_308_element_control&)
{
    return stop();
}

bool sigma_308_linux_fb::get_input_endpoint(std::uint32_t index,
                                           bsp_308g::input_endpoint& endpoint) const
{
    if (index != 0 || !m_bsp || m_running) { return false; }
    endpoint = {m_bsp, index, false, true, E_MI_SYS_BIND_TYPE_FRAME_BASE};
    return true;
}

std::int32_t sigma_308_linux_fb::get_input_media_info(std::uint32_t index,
                                                    hal::media_info& info) const
{
    if (index != 0) { return hal::CONTROL_INVALID_ARGUMENT; }
    if (!m_bsp) { return hal::CONTROL_INVALID_STATE; }
    const auto input = m_bsp->get_inport(index);
    if (!input || !input->is_connected()) { return hal::CONTROL_INVALID_STATE; }
    const auto media = input->get_mediainfo();
    if (!media || media->v.rc.w <= 0 || media->v.rc.h <= 0 || input->get_fps() <= 0) {
        return hal::CONTROL_INVALID_STATE;
    }
    info = {static_cast<std::uint32_t>(media->v.rc.w),
            static_cast<std::uint32_t>(media->v.rc.h), hal::pixel_format::NV12,
            static_cast<std::uint32_t>(input->get_fps()), 1};
    return hal::CONTROL_OK;
}

}

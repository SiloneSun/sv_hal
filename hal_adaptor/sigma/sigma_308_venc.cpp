#include "utils/logging.h"
#include "sigma_308_venc.h"
#include "bsp/308g/venc.h"
#include "bsp/308g/venc_profiles.h"
#include <limits>

namespace hal_adaptor {
namespace {

sv::sv_subtype platform_codec(hal::video_codec codec)
{
    switch (codec) {
    case hal::video_codec::H264: return sv::subtype_h264;
    case hal::video_codec::H265: return sv::subtype_h265;
    case hal::video_codec::MJPEG: return sv::subtype_jpeg;
    default: return sv::subtype_udef;
    }
}

std::int32_t validate_config(const hal::venc_config& config)
{
    if (!config.width || !config.height || !config.fps_num || !config.fps_den ||
        !config.bitrate_bps ||
        (config.codec != hal::video_codec::MJPEG && !config.gop_frames)) {
        return hal::CONTROL_INVALID_ARGUMENT;
    }
    // 首版平台范围；只接受整数 fps，不静默舍入分数帧率或码率。
    if (platform_codec(config.codec) == sv::subtype_udef ||
        config.rate_control != hal::rate_control_mode::CBR ||
        config.width < 16 || config.width > 3840 || config.height < 16 || config.height > 2160 ||
        config.width % 2 || config.height % 2 || config.fps_num % config.fps_den ||
        config.fps_num / config.fps_den > 30 ||
        config.bitrate_bps > static_cast<unsigned>(std::numeric_limits<int>::max()) ||
        config.gop_frames > static_cast<unsigned>(std::numeric_limits<int>::max())) {
        return hal::CONTROL_UNSUPPORTED;
    }
    return hal::CONTROL_OK;
}

}

std::int32_t sigma_308_venc::get_supported_profiles(std::vector<hal::venc_profile>& profiles) const
{
    std::vector<hal::venc_profile> result;
    for (const auto& item : bsp_308g::get_venc_profiles()) {
        const auto codec = item.codec == bsp_308g::profile_codec::h264 ? hal::video_codec::H264 :
            item.codec == bsp_308g::profile_codec::h265 ? hal::video_codec::H265 : hal::video_codec::MJPEG;
        result.push_back({codec, item.width, item.height, item.fps, 1, item.bitrate_bps});
    }
    profiles.swap(result);
    return hal::CONTROL_OK;
}

sigma_308_venc::~sigma_308_venc()
{
    if (stop() != 0) { SV_LOG_ERROR("adaptor.venc", "308G VENC: destructor stop failed"); }
    m_bsp.reset();
}

std::int32_t sigma_308_venc::set_config(const hal::venc_config& config)
{
    if (m_bsp || m_active) { return hal::CONTROL_INVALID_STATE; }
    const auto status = validate_config(config);
    if (status != 0) { return status; }
    update_config(config);
    return hal::CONTROL_OK;
}

std::int32_t sigma_308_venc::request_keyframe()
{
    if (!m_bsp || !m_active) { return hal::CONTROL_INVALID_STATE; }
    hal::venc_config config;
    get_config(config);
    if (config.codec != hal::video_codec::H264) { return hal::CONTROL_UNSUPPORTED; }
    m_bsp->request_idr(); // 原接口无返回值；不宣称硬件已生成IDR。
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_venc::init()
{
    if (m_bsp) { return hal::CONTROL_OK; }
    hal::venc_config config;
    get_config(config);
    const auto status = validate_config(config);
    if (status != 0) { return static_cast<std::int8_t>(status); }
    auto encoder = bsp_308g::create_venc({platform_codec(config.codec), config.width,
        config.height, config.fps_num / config.fps_den, config.bitrate_bps, config.gop_frames});
    if (!encoder) { return hal::CONTROL_INVALID_STATE; }
    const auto input = encoder->get_inport(0);
    if (!input) { return hal::CONTROL_INVALID_STATE; }
    input->set_fps(config.fps_num / config.fps_den);
    m_bsp = std::move(encoder);
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_venc::deinit()
{
    if (m_active) { return hal::CONTROL_INVALID_STATE; }
    if (!m_bsp) { return hal::CONTROL_OK; }
    if (m_encoded_consumer) { return hal::CONTROL_INVALID_STATE; }
    if (m_bsp->get_inport(0)->is_connected() || m_bsp->get_outport(0)->is_connected()) {
        return hal::CONTROL_INVALID_STATE;
    }
    auto* runtime = dynamic_cast<bsp_308g::venc_runtime*>(m_bsp.get());
    if (!runtime || !runtime->release_channel()) { return hal::CONTROL_INVALID_STATE; }
    m_bsp.reset();
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_venc::start()
{
    if (m_active) { return hal::CONTROL_INVALID_STATE; }
    if (!m_bsp || !m_bsp->get_inport(0)->is_connected() ||
        !m_bsp->get_outport(0)->is_connected()) { return hal::CONTROL_INVALID_STATE; }
    auto* runtime = dynamic_cast<bsp_308g::venc_runtime*>(m_bsp.get());
    if (!runtime) { return hal::CONTROL_UNSUPPORTED; }
    m_active = true;
    return runtime->start_capture() ? hal::CONTROL_OK : hal::CONTROL_INVALID_STATE;
}

std::int8_t sigma_308_venc::stop()
{
    if (!m_bsp) { return hal::CONTROL_OK; }
    auto* runtime = dynamic_cast<bsp_308g::venc_runtime*>(m_bsp.get());
    if (!runtime || !runtime->stop_capture()) { return hal::CONTROL_INVALID_STATE; }
    m_active = false;
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_venc::start_with(sigma_308_element_control&) { return start(); }
std::int8_t sigma_308_venc::stop_with(sigma_308_element_control&) { return stop(); }

bool sigma_308_venc::get_input_endpoint(std::uint32_t port, bsp_308g::input_endpoint& endpoint) const
{
    if (port != 0 || !m_bsp || m_active) { return false; }
    // 首版只接受 SCL 的硬件 FRAME_BASE 绑定，不启用软件注入或隐藏像素拷贝。
    endpoint = {m_bsp, 0, true, false, E_MI_SYS_BIND_TYPE_FRAME_BASE};
    return true;
}

std::int32_t sigma_308_venc::get_input_media_info(std::uint32_t port, hal::media_info& info) const
{
    if (port != 0) { return hal::CONTROL_INVALID_ARGUMENT; }
    if (!m_bsp) { return hal::CONTROL_INVALID_STATE; }
    const auto input = m_bsp->get_inport(0);
    const auto media = input->is_connected() ? input->get_mediainfo() : nullptr;
    if (!media || input->get_fps() <= 0) { return hal::CONTROL_INVALID_STATE; }
    info = {media->v.rc.w, media->v.rc.h, hal::pixel_format::NV12,
            static_cast<unsigned>(input->get_fps()), 1};
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_venc::connect_next(hal::node& next, std::uint32_t out, std::uint32_t in)
{
    if (out != 0) { return hal::CONTROL_INVALID_ARGUMENT; }
    if (auto* consumer = dynamic_cast<bsp_308g::encoded_consumer*>(&next)) {
        auto* runtime = m_bsp ? dynamic_cast<bsp_308g::venc_runtime*>(m_bsp.get()) : nullptr;
        if (in != 0 || !runtime || (m_encoded_consumer && m_encoded_consumer != &next)) {
            return hal::CONTROL_INVALID_STATE;
        }
        if (!runtime->attach(consumer)) { return hal::CONTROL_RESOURCE_BUSY; }
        m_encoded_consumer = &next;
        return hal::CONTROL_OK;
    }
    if (!m_bsp || m_active || !m_bsp->get_inport(0)->is_connected()) {
        return hal::CONTROL_INVALID_STATE;
    }
    const auto* endpoint = dynamic_cast<const sigma_308_endpoint*>(&next);
    bsp_308g::input_endpoint target;
    if (!endpoint || !endpoint->get_input_endpoint(in, target) ||
        !target.element || !target.software_callback) { return hal::CONTROL_UNSUPPORTED; }
    const auto input = target.element->get_inport(target.port);
    if (!input || input->is_connected()) { return hal::CONTROL_INVALID_STATE; }
    return m_bsp->connect_next(target.element, 0, target.port, E_MI_SYS_BIND_TYPE_FRAME_BASE)
        ? hal::CONTROL_OK : hal::CONTROL_INVALID_STATE;
}

std::int8_t sigma_308_venc::disconnect_next(hal::node& next, std::uint32_t out, std::uint32_t in)
{
    if (out != 0) { return hal::CONTROL_INVALID_ARGUMENT; }
    if (auto* consumer = dynamic_cast<bsp_308g::encoded_consumer*>(&next)) {
        auto* runtime = m_bsp ? dynamic_cast<bsp_308g::venc_runtime*>(m_bsp.get()) : nullptr;
        if (in != 0 || !runtime || m_encoded_consumer != &next) { return hal::CONTROL_INVALID_STATE; }
        if (!runtime->detach(consumer)) { return hal::CONTROL_INVALID_STATE; }
        m_encoded_consumer = nullptr;
        return hal::CONTROL_OK;
    }
    if (!m_bsp || m_active) { return hal::CONTROL_INVALID_STATE; }
    const auto* endpoint = dynamic_cast<const sigma_308_endpoint*>(&next);
    bsp_308g::input_endpoint target;
    if (!endpoint || !endpoint->get_input_endpoint(in, target) || !target.element) {
        return hal::CONTROL_UNSUPPORTED;
    }
    const auto input = target.element->get_inport(target.port);
    if (!input || input->m_connect_port.lock() != m_bsp->get_outport(0)) {
        return hal::CONTROL_INVALID_STATE;
    }
    target.element->disconnect_inport(target.port);
    return input->is_connected() ? hal::CONTROL_INVALID_STATE : hal::CONTROL_OK;
}

}

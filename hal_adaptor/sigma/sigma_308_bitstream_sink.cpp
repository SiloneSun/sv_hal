#include "sigma_308_bitstream_sink.h"
#include "utils/logging.h"
#include "bsp/308g/bitstream_file.h"
#include <atomic>
#include <utility>

namespace hal_adaptor {

sigma_308_bitstream_sink::~sigma_308_bitstream_sink()
{
    if (stop() != 0) { stop(); }
    m_bsp.reset();
}

std::int32_t sigma_308_bitstream_sink::set_path(const std::string& path)
{
    if (path.empty() || path.find('\0') != std::string::npos) {
        SV_LOG_ERROR("adaptor.bitstream", "308G sink set_path rejected: reason=invalid_path empty=%d embedded_nul=%d",
                     path.empty(), path.find('\0') != std::string::npos);
        return hal::CONTROL_INVALID_ARGUMENT;
    }
    if (m_active) {
        SV_LOG_ERROR("adaptor.bitstream", "308G sink set_path rejected: reason=active active=%d bsp_present=%d old_path=%s new_path=%s",
                     m_active, static_cast<bool>(m_bsp), m_path.c_str(), path.c_str());
        return hal::CONTROL_INVALID_STATE;
    }
    auto saved = path;
    if (m_bsp && !m_bsp->set_path(path)) {
        SV_LOG_ERROR("adaptor.bitstream", "308G sink set_path rejected: reason=bsp_rejected active=%d old_path=%s new_path=%s",
                     m_active, m_path.c_str(), path.c_str());
        return hal::CONTROL_INVALID_STATE;
    }
    m_path.swap(saved);
    return hal::CONTROL_OK;
}

std::int32_t sigma_308_bitstream_sink::get_created_path(std::string& path) const
{
    if (!m_bsp) { return hal::CONTROL_INVALID_STATE; }
    path = m_bsp->created_path();
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_bitstream_sink::init()
{
    if (m_bsp) { return hal::CONTROL_OK; }
    // 软件消费者以名称登记回调，避免不同工厂产生的独立文件节点重名。
    static std::atomic<std::uint32_t> sequence{0};
    auto file = std::make_shared<bsp_308g::bitstream_file>(
        "hal308_bitstream_" + std::to_string(sequence.fetch_add(1, std::memory_order_relaxed)));
    if (!file->get_inport(0) || (!m_path.empty() && !file->set_path(m_path))) {
        return hal::CONTROL_INVALID_STATE;
    }
    // init 不打开文件，立即提供可绑定的软件输入端点。
    m_bsp = std::move(file);
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_bitstream_sink::deinit()
{
    if (m_active) { return hal::CONTROL_INVALID_STATE; }
    if (!m_bsp) { return hal::CONTROL_OK; }
    if (m_bsp->get_inport(0)->is_connected() || !m_bsp->stop()) { return hal::CONTROL_INVALID_STATE; }
    m_bsp.reset();
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_bitstream_sink::start()
{
    if (m_active) { return hal::CONTROL_INVALID_STATE; }
    if (!m_bsp) { return hal::CONTROL_INVALID_STATE; }
    // 即使部分启动失败，也要求 pipeline 经过 stop 清理后再释放。
    m_active = true;
    return m_bsp->start() ? hal::CONTROL_OK : hal::CONTROL_INVALID_STATE;
}

std::int8_t sigma_308_bitstream_sink::stop()
{
    if (!m_bsp) { return hal::CONTROL_OK; }
    if (!m_bsp->stop()) { return hal::CONTROL_INVALID_STATE; }
    m_active = false;
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_bitstream_sink::start_with(sigma_308_element_control&) { return start(); }
std::int8_t sigma_308_bitstream_sink::stop_with(sigma_308_element_control&) { return stop(); }

bool sigma_308_bitstream_sink::get_input_endpoint(
    std::uint32_t index, bsp_308g::input_endpoint& endpoint) const
{
    if (index != 0 || !m_bsp || m_active) { return false; }
    endpoint = {m_bsp, index, false, true, E_MI_SYS_BIND_TYPE_FRAME_BASE};
    return true;
}

std::int32_t sigma_308_bitstream_sink::get_input_media_info(
    std::uint32_t index, hal::media_info& info) const
{
    if (index != 0) { return hal::CONTROL_INVALID_ARGUMENT; }
    if (!m_bsp) { return hal::CONTROL_INVALID_STATE; }
    const auto input = m_bsp->get_inport(index);
    const auto media = input && input->is_connected() ? input->get_mediainfo() : nullptr;
    if (!media || media->v.rc.w <= 0 || media->v.rc.h <= 0 || input->get_fps() <= 0) {
        return hal::CONTROL_INVALID_STATE;
    }
    // 当前 media_info 没有编码格式字段，不能把裸码流标记成 NV12。
    info = {static_cast<std::uint32_t>(media->v.rc.w),
            static_cast<std::uint32_t>(media->v.rc.h), hal::pixel_format::UNKNOWN,
            static_cast<std::uint32_t>(input->get_fps()), 1};
    return hal::CONTROL_OK;
}

}

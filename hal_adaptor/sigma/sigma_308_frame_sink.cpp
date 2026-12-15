#include "utils/logging.h"
#include "sigma_308_frame_sink.h"
#include "sigma_308_element_control.h"
#include "sv_render_file.h"
#include <atomic>
#include <utility>

namespace hal_adaptor {

sigma_308_frame_sink::~sigma_308_frame_sink()
{
    stop();
    // 正常路径先由 pipeline 拆链；最后一个引用释放时关闭并刷新文件。
    m_bsp.reset();
}

std::int8_t sigma_308_frame_sink::prepare_file(const std::string& path)
{
    // target_count=0：持续保存，直至上游停止，不注册完成回调线程。
    // BSP 按节点名称登记回调；多个 file 共享 pull 时，名称必须各不相同。
    static std::atomic<std::uint32_t> sequence{0};
    const auto name = std::string("hal308_file_") +
                      std::to_string(sequence.fetch_add(1, std::memory_order_relaxed));
    auto file = sv::sv_render_file::get_instance(name, path, 0);
    if (!file) {
        SV_LOG_ERROR("adaptor.file", "308G file: failed to open '%s'", path.c_str());
        return hal::CONTROL_INVALID_STATE;
    }
    if (!file->get_inport(0)) { return hal::CONTROL_INVALID_STATE; }
    m_bsp = std::move(file);
    return hal::CONTROL_OK;
}

std::int32_t sigma_308_frame_sink::set_path(const std::string& path)
{
    if (path.empty() || path.find('\0') != std::string::npos) {
        return hal::CONTROL_INVALID_ARGUMENT;
    }
    if (m_running) { return hal::CONTROL_INVALID_STATE; }
    // BSP 无换文件接口；已经打开的文件必须先拆链并 deinit 才能更换。
    if (m_bsp) { return path == m_path ? hal::CONTROL_OK : hal::CONTROL_INVALID_STATE; }
    if (m_initialized) {
        const auto status = prepare_file(path);
        if (status != 0) { return status; }
    }
    m_path = path;
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_frame_sink::init()
{
    if (m_initialized) { return hal::CONTROL_OK; }
    if (!m_path.empty()) {
        const auto status = prepare_file(m_path);
        if (status != 0) { return status; }
    }
    // 支持 init 后 set_path；路径尚未设置时，不提供可绑定的 BSP 输入口。
    m_initialized = true;
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_frame_sink::deinit()
{
    if (m_running) { return hal::CONTROL_INVALID_STATE; }
    if (m_bsp && m_bsp->get_inport(0)->is_connected()) {
        return hal::CONTROL_INVALID_STATE;
    }
    m_bsp.reset();
    m_initialized = false;
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_frame_sink::check_start() const
{
    if (!m_initialized || !m_bsp) { return hal::CONTROL_INVALID_STATE; }
    const auto input = m_bsp->get_inport(0);
    return input && input->is_connected() ? hal::CONTROL_OK : hal::CONTROL_INVALID_STATE;
}

std::int8_t sigma_308_frame_sink::start()
{
    if (m_running) { return hal::CONTROL_OK; }
    const auto status = check_start();
    if (status != 0) { return status; }
    sigma_308_start_element(m_bsp);
    m_running = true;
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_frame_sink::stop()
{
    if (m_running) { sigma_308_stop_element(m_bsp); }
    m_running = false;
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_frame_sink::start_with(sigma_308_element_control& control)
{
    if (m_running) { return hal::CONTROL_OK; }
    const auto status = check_start();
    if (status != 0) { return status; }
    control.start_one(m_bsp);
    m_running = true;
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_frame_sink::stop_with(sigma_308_element_control& control)
{
    if (m_running) { control.stop_one(m_bsp); }
    m_running = false;
    return hal::CONTROL_OK;
}

bool sigma_308_frame_sink::get_input_endpoint(std::uint32_t index,
                                             bsp_308g::input_endpoint& endpoint) const
{
    if (index != 0 || !m_initialized || !m_bsp || m_running) { return false; }
    // bind_type 对软件回调无意义；禁止将 file 当成 MI 硬件模块直接绑定。
    endpoint = {m_bsp, index, false, true, E_MI_SYS_BIND_TYPE_FRAME_BASE};
    return true;
}

std::int32_t sigma_308_frame_sink::get_input_media_info(std::uint32_t index,
                                                      hal::media_info& info) const
{
    if (index != 0) { return hal::CONTROL_INVALID_ARGUMENT; }
    if (!m_initialized || !m_bsp) { return hal::CONTROL_INVALID_STATE; }
    const auto input = m_bsp->get_inport(index);
    if (!input || !input->is_connected()) { return hal::CONTROL_INVALID_STATE; }
    const auto media = input->get_mediainfo();
    if (!media || media->v.rc.w <= 0 || media->v.rc.h <= 0 || input->get_fps() <= 0) {
        return hal::CONTROL_INVALID_STATE;
    }
    // 当前 308G SCL 的 subtype_yuv420 为 NV12；file 本身不改变像素格式。
    const auto format = input->get_subtype() == sv::subtype_yuv420
        ? hal::pixel_format::NV12 : hal::pixel_format::UNKNOWN;
    info = {static_cast<std::uint32_t>(media->v.rc.w),
            static_cast<std::uint32_t>(media->v.rc.h), format,
            static_cast<std::uint32_t>(input->get_fps()), 1};
    return hal::CONTROL_OK;
}

}

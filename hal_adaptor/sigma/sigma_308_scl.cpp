#include "sigma_308_scl.h"
#include "sigma_308_element_control.h"
#include "bsp/308g/nv12_pull.h"
#include "sv_scl.h"
#include <mutex>
#include <utility>

namespace hal_adaptor {

sigma_308_scl::sigma_308_scl(std::uint32_t width, std::uint32_t height)
    : hal_scl(1, 3), m_width(width), m_height(height) {}

sigma_308_scl::~sigma_308_scl()
{
    stop();
    // 正常路径中 pull 已由最后一个下游断开时释放。
    // 析构兜底仍先拆除隐含的 SCL -> pull 边，避免 BSP 留下失效 owner。
    for (const auto& item : m_pulls) { item.second->disconnect_inport(0); }
    m_pulls.clear();
    m_bsp.reset();
}

std::int8_t sigma_308_scl::init()
{
    if (m_bsp) { return hal::CONTROL_OK; }
    if (!m_width || !m_height || m_width > 65535 || m_height > 65535 ||
        m_width % 2 || m_height % 2) {
        return hal::CONTROL_INVALID_ARGUMENT;
    }
    // 与 SEE0115 非 REC_USE_FRAME_MODE 的资源分配一致。
    // 独立应用使用：不得与其他代码同时修改该进程的 HWSCL 分配。
    static std::once_flag configure_hwscl;
    std::call_once(configure_hwscl, [] {
        sv::sv_scl::g_hwscl[sv::sv_scl::type_dma0] = 0;
        sv::sv_scl::g_hwscl[sv::sv_scl::type_isp_realtime0] =
            E_MI_SCL_HWSCL0 | E_MI_SCL_HWSCL1 | E_MI_SCL_HWSCL2;
        return;
    });
    auto scl = sv::sv_scl::get_instance("hal308_scl", sv::sv_scl::type_isp_realtime0);
    if (!scl) {
        LOGD("308G SCL: creation failed");
        return hal::CONTROL_INVALID_STATE;
    }
    // get_instance 内部已 init/start，不再重复 init。
    // 出错时局部 shared_ptr 析构，BSP 回收已经启动的 channel。
    const auto input = scl->get_inport(0);
    const auto output = scl->get_outport(0);
    if (!input || !output) { return hal::CONTROL_INVALID_STATE; }
    sv::sv_mediainfo media{};
    media.v.rc.w = m_width;
    media.v.rc.h = m_height;
    if (!output->set_mediainfo(media) || !output->set_subtype(sv::subtype_yuv420) ||
        !output->set_depth(2, 4)) {
        LOGD("308G SCL: output configuration failed");
        return hal::CONTROL_INVALID_STATE;
    }
    // 有效尺寸不扩大到 32 对齐；硬件仍可能存在 stride/padding。
    output->set_align_32(false);
    m_bsp = std::move(scl);
    m_channel_started = true;
    LOGD("308G SCL: output[0]=%ux%u NV12", static_cast<unsigned>(m_width),
         static_cast<unsigned>(m_height));
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_scl::deinit()
{
    if (m_running) { return hal::CONTROL_INVALID_STATE; }
    if (!m_bsp) { return hal::CONTROL_OK; }
    if (!m_pulls.empty()) { return hal::CONTROL_INVALID_STATE; }
    if (m_bsp->get_inport(0)->is_connected()) { return hal::CONTROL_INVALID_STATE; }
    const auto output = m_bsp->get_outport(0);
    if (output && output->is_connected()) { return hal::CONTROL_INVALID_STATE; }
    stop();
    m_bsp.reset();
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_scl::check_start() const
{
    if (!m_bsp) { return hal::CONTROL_INVALID_STATE; }
    const auto input = m_bsp->get_inport(0);
    if (!input || !input->is_connected() || input->get_fps() <= 0) {
        return hal::CONTROL_INVALID_STATE;
    }
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_scl::start()
{
    if (m_running) { return hal::CONTROL_OK; }
    const auto status = check_start();
    if (status != 0) { return status; }
    if (!m_channel_started) { sigma_308_start_element(m_bsp); }
    m_channel_started = true;
    const auto pull_status = start_pulls();
    if (pull_status != 0) { stop(); return pull_status; }
    m_running = true;
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_scl::stop()
{
    const auto status = stop_pulls();
    if (status != 0) { return status; }
    if (m_channel_started) { sigma_308_stop_element(m_bsp); }
    m_channel_started = false;
    m_running = false;
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_scl::start_with(sigma_308_element_control& control)
{
    if (m_running) { return hal::CONTROL_OK; }
    const auto status = check_start();
    if (status != 0) { return status; }
    if (!m_channel_started) { control.start_one(m_bsp); }
    m_channel_started = true;
    const auto pull_status = start_pulls();
    if (pull_status != 0) { stop_with(control); return pull_status; }
    m_running = true;
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_scl::stop_with(sigma_308_element_control& control)
{
    const auto status = stop_pulls();
    if (status != 0) { return status; }
    if (m_channel_started) { control.stop_one(m_bsp); }
    m_channel_started = false;
    m_running = false;
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_scl::start_pulls()
{
    for (const auto& item : m_pulls) {
        if (!item.second->start_capture()) {
            LOGD("308G SCL: failed to start pull for output[%u]", item.first);
            return hal::CONTROL_INVALID_STATE;
        }
    }
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_scl::stop_pulls()
{
    // 先等待软件取帧线程退出，之后才能停 channel 和下游 file。
    for (const auto& item : m_pulls) {
        if (!item.second->stop_capture()) { return hal::CONTROL_INVALID_STATE; }
    }
    return hal::CONTROL_OK;
}

bool sigma_308_scl::get_input_endpoint(std::uint32_t index, bsp_308g::input_endpoint& endpoint) const
{
    if (index != 0 || !m_bsp || m_running) { return false; }
    // 本实例是 ISP realtime0 类型；不声明软件注入或 framebase 输入能力。
    endpoint = {m_bsp, index, true, false, E_MI_SYS_BIND_TYPE_REALTIME};
    return true;
}

std::int32_t sigma_308_scl::get_input_media_info(std::uint32_t index, hal::media_info& info) const
{
    if (index != 0) { return hal::CONTROL_INVALID_ARGUMENT; }
    if (!m_bsp) { return hal::CONTROL_INVALID_STATE; }
    const auto port = m_bsp->get_inport(index);
    if (!port || !port->is_connected()) { return hal::CONTROL_INVALID_STATE; }
    const auto media = port->get_mediainfo();
    if (!media || media->v.rc.w <= 0 || media->v.rc.h <= 0 || port->get_fps() <= 0) {
        return hal::CONTROL_INVALID_STATE;
    }
    // 当前固定接 ISP NV12 输出，不用 SCL 输出尺寸覆盖输入尺寸。
    info = {static_cast<std::uint32_t>(media->v.rc.w),
            static_cast<std::uint32_t>(media->v.rc.h), hal::pixel_format::NV12,
            static_cast<std::uint32_t>(port->get_fps()), 1};
    return hal::CONTROL_OK;
}

std::int32_t sigma_308_scl::get_output_media_info(std::uint32_t index, hal::media_info& info) const
{
    if (index >= 3) { return hal::CONTROL_INVALID_ARGUMENT; }
    if (index != 0) { return hal::CONTROL_UNSUPPORTED; }
    if (!m_bsp) { return hal::CONTROL_INVALID_STATE; }
    const auto input = m_bsp->get_inport(0);
    if (!input || !input->is_connected()) { return hal::CONTROL_INVALID_STATE; }
    const auto port = m_bsp->get_outport(index);
    const auto media = port ? port->get_mediainfo() : nullptr;
    if (!media || media->v.rc.w <= 0 || media->v.rc.h <= 0 || port->get_fps() <= 0) {
        return hal::CONTROL_INVALID_STATE;
    }
    info = {static_cast<std::uint32_t>(media->v.rc.w),
            static_cast<std::uint32_t>(media->v.rc.h), hal::pixel_format::NV12,
            static_cast<std::uint32_t>(port->get_fps()), 1};
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_scl::connect_next(hal::node& next, std::uint32_t out, std::uint32_t in)
{
    if (!m_bsp || m_running) { return hal::CONTROL_INVALID_STATE; }
    if (out >= 3) { return hal::CONTROL_INVALID_ARGUMENT; }
    if (out != 0) { return hal::CONTROL_UNSUPPORTED; }
    if (!m_bsp->get_inport(0)->is_connected()) { return hal::CONTROL_INVALID_STATE; }
    const auto* endpoint = dynamic_cast<const sigma_308_endpoint*>(&next);
    bsp_308g::input_endpoint target;
    if (!endpoint || !endpoint->get_input_endpoint(in, target)) {
        return hal::CONTROL_UNSUPPORTED;
    }
    if (!target.element) { return hal::CONTROL_INVALID_STATE; }
    const auto input = target.element->get_inport(target.port);
    if (!input || input->is_connected()) { return hal::CONTROL_INVALID_STATE; }
    // 两种能力可同时存在；硬件绑定成功时无需取帧及像素拷贝。
    if (target.hardware_binding) {
        if (m_bsp->connect_next(target.element, out, target.port, target.bind_type)) {
            return hal::CONTROL_OK;
        }
        if (!target.software_callback || input->is_connected()) {
            return hal::CONTROL_INVALID_STATE;
        }
    }
    if (!target.software_callback) { return hal::CONTROL_UNSUPPORTED; }

    auto found = m_pulls.find(out);
    const bool created = found == m_pulls.end();
    if (created) {
        const auto name = std::string("hal308_scl_") + std::to_string(m_bsp->get_chnid()) +
                          "_pull_" + std::to_string(out);
        auto pull = std::make_shared<bsp_308g::nv12_pull>(name, m_width, m_height);
        if (!m_bsp->connect_next(pull, out, 0, E_MI_SYS_BIND_TYPE_FRAME_BASE)) {
            return hal::CONTROL_INVALID_STATE;
        }
        found = m_pulls.emplace(out, std::move(pull)).first;
    }
    if (!found->second->connect_next(target.element, 0, target.port,
                                     E_MI_SYS_BIND_TYPE_FRAME_BASE)) {
        if (created) {
            found->second->disconnect_inport(0);
            m_pulls.erase(found);
        }
        return hal::CONTROL_INVALID_STATE;
    }
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_scl::disconnect_next(hal::node& next, std::uint32_t out, std::uint32_t in)
{
    if (!m_bsp || m_running) { return hal::CONTROL_INVALID_STATE; }
    if (out >= 3) { return hal::CONTROL_INVALID_ARGUMENT; }
    if (out != 0) { return hal::CONTROL_UNSUPPORTED; }
    const auto* endpoint = dynamic_cast<const sigma_308_endpoint*>(&next);
    bsp_308g::input_endpoint target;
    if (!endpoint || !endpoint->get_input_endpoint(in, target) || !target.element) {
        return hal::CONTROL_UNSUPPORTED;
    }
    const auto input = target.element->get_inport(target.port);
    if (!input) { return hal::CONTROL_INVALID_STATE; }
    const auto upstream = input->m_connect_port.lock();
    if (upstream == m_bsp->get_outport(out)) {
        target.element->disconnect_inport(target.port);
        return input->is_connected() ? hal::CONTROL_INVALID_STATE : hal::CONTROL_OK;
    }
    const auto found = m_pulls.find(out);
    if (found == m_pulls.end() || upstream != found->second->get_outport(0)) {
        return hal::CONTROL_INVALID_STATE;
    }
    // 已停止时拆除一条软件边；还有其他消费者就保留 pull。
    target.element->disconnect_inport(target.port);
    if (input->is_connected()) { return hal::CONTROL_INVALID_STATE; }
    if (!found->second->get_outport(0)->is_connected()) {
        found->second->disconnect_inport(0);
        if (found->second->get_inport(0)->is_connected()) { return hal::CONTROL_INVALID_STATE; }
        m_pulls.erase(found);
    }
    return hal::CONTROL_OK;
}

}

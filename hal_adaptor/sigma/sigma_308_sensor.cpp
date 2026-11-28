#include "sigma_308_sensor.h"
#include "sigma_308_element_control.h"
#include "sv_vif.h"
#include <utility>

namespace hal_adaptor {

sigma_308_sensor::~sigma_308_sensor()
{
    stop();
}

std::int8_t sigma_308_sensor::init()
{
    if (m_bsp) { return hal::CONTROL_OK; }

    // get_instance 已完成 VIF 初始化，不能再次调用 init()。
    auto vif = sv::sv_vif::get_instance("hal308_vif", {0}, 0, true, 4);
    if (!vif) {
        LOGD("308G sensor: failed to create VIF");
        return hal::CONTROL_INVALID_STATE;
    }
    if (!vif->set_fps(30)) {
        LOGD("308G sensor: failed to set 30fps");
        return hal::CONTROL_INVALID_STATE;
    }
    auto port = vif->get_outport(0);
    if (!port || !port->set_depth(0, 3)) {
        LOGD("308G sensor: failed to configure VIF output depth");
        return hal::CONTROL_INVALID_STATE;
    }
    m_bsp = std::move(vif);
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_sensor::deinit()
{
    if (m_running) { return hal::CONTROL_INVALID_STATE; }
    if (!m_bsp) { return hal::CONTROL_OK; }
    const auto port = m_bsp->get_outport(0);
    if (port && port->is_connected()) { return hal::CONTROL_INVALID_STATE; }
    // sv_vif 的析构负责清理 port、VIF device 和关联的 group/sensor。
    m_bsp.reset();
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_sensor::start()
{
    if (!m_bsp) { return hal::CONTROL_INVALID_STATE; }
    if (m_running) { return hal::CONTROL_OK; }
    sigma_308_start_element(m_bsp);
    // 仅记录启停调用状态；底层 sv_graph 不透传虚函数的执行结果。
    m_running = true;
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_sensor::stop()
{
    if (!m_running) { return hal::CONTROL_OK; }
    sigma_308_stop_element(m_bsp);
    m_running = false;
    return hal::CONTROL_OK;
}

// pipeline backend 路径：使用 pipeline 自己持有的执行工具。
std::int8_t sigma_308_sensor::start_with(sigma_308_element_control& control)
{
    if (!m_bsp) { return hal::CONTROL_INVALID_STATE; }
    if (m_running) { return hal::CONTROL_OK; }
    control.start_one(m_bsp);
    m_running = true;
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_sensor::stop_with(sigma_308_element_control& control)
{
    if (!m_running) { return hal::CONTROL_OK; }
    control.stop_one(m_bsp);
    m_running = false;
    return hal::CONTROL_OK;
}

std::int32_t sigma_308_sensor::set_exposure(std::uint32_t)
{
    // 待对接真实 ISP AE 控制，不再使用原来的内存变量模拟硬件成功。
    return hal::CONTROL_UNSUPPORTED;
}

std::int32_t sigma_308_sensor::get_exposure(std::uint32_t&)
{
    return hal::CONTROL_UNSUPPORTED;
}

std::int32_t sigma_308_sensor::get_output_media_info(std::uint32_t index, hal::media_info& info) const
{
    if (index != 0) { return hal::CONTROL_INVALID_ARGUMENT; }
    if (!m_bsp) { return hal::CONTROL_INVALID_STATE; }
    const auto port = m_bsp->get_outport(index);
    const auto media = port ? port->get_mediainfo() : nullptr;
    if (!media || media->v.rc.w <= 0 || media->v.rc.h <= 0 || port->get_fps() <= 0) {
        return hal::CONTROL_INVALID_STATE;
    }
    // 当前 HAL 枚举只有 I420，不能把 VIF 的 Bayer RAW 错报为 I420。
    // 待明确 RAW 位深等通用格式定义后，再补充精确格式转换。
    info = {static_cast<std::uint32_t>(media->v.rc.w),
            static_cast<std::uint32_t>(media->v.rc.h), hal::pixel_format::UNKNOWN,
            static_cast<std::uint32_t>(port->get_fps()), 1};
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_sensor::connect_next(hal::node& next, std::uint32_t out, std::uint32_t in)
{
    if (!m_bsp || m_running) { return hal::CONTROL_INVALID_STATE; }
    if (out != 0) { return hal::CONTROL_INVALID_ARGUMENT; }
    const auto* endpoint = dynamic_cast<const sigma_308_endpoint*>(&next);
    bsp_308g::input_endpoint target;
    if (!endpoint || !endpoint->get_input_endpoint(in, target)) {
        return hal::CONTROL_UNSUPPORTED;
    }
    // Sensor 首版只接硬件 ISP；隐藏 pull 在后续 SCL 适配中实现。
    if (!target.hardware_binding) { return hal::CONTROL_UNSUPPORTED; }
    if (!target.element || target.port >= static_cast<std::uint32_t>(target.element->get_inport_count())) {
        return hal::CONTROL_INVALID_ARGUMENT;
    }
    const auto input = target.element->get_inport(target.port);
    if (!input || input->is_connected()) { return hal::CONTROL_INVALID_STATE; }
    if (!m_bsp->connect_next(target.element, out, target.port, target.bind_type)) {
        LOGD("308G sensor: VIF downstream bind failed");
        return hal::CONTROL_INVALID_STATE;
    }
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_sensor::disconnect_next(hal::node& next, std::uint32_t out, std::uint32_t in)
{
    if (!m_bsp || m_running) { return hal::CONTROL_INVALID_STATE; }
    if (out != 0) { return hal::CONTROL_INVALID_ARGUMENT; }
    const auto* endpoint = dynamic_cast<const sigma_308_endpoint*>(&next);
    bsp_308g::input_endpoint target;
    if (!endpoint || !endpoint->get_input_endpoint(in, target) || !target.element) {
        return hal::CONTROL_UNSUPPORTED;
    }
    if (target.port >= static_cast<std::uint32_t>(target.element->get_inport_count())) {
        return hal::CONTROL_INVALID_ARGUMENT;
    }
    const auto input = target.element->get_inport(target.port);
    if (!input || input->m_connect_port.lock() != m_bsp->get_outport(out)) {
        return hal::CONTROL_INVALID_STATE;
    }
    // 返回空指针也可能已成功拆链（一对多时上游仍有其他连接），需检查输入口。
    target.element->disconnect_inport(target.port);
    return input->is_connected() ? hal::CONTROL_INVALID_STATE : hal::CONTROL_OK;
}

}

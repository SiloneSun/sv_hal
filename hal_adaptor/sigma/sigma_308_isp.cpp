#include "sigma_308_isp.h"
#include "sigma_308_element_control.h"
#include "bsp/308g/preview_isp.h"
#include "bsp/308g/calibration/calibrate_service.h"
#include "mi_sensor.h"
#include <cstring>
#include <fstream>
#include <utility>

namespace hal_adaptor {

sigma_308_isp::~sigma_308_isp()
{
    stop();
    // 不提前清除校准接口；BSP 析构会等待 IQ/校准线程退出。
    m_bsp.reset();
}

std::int8_t sigma_308_isp::init()
{
    if (m_bsp) { return hal::CONTROL_OK; }
    // 与 SEE0115 一致：先初始化 Sensor/VIF，再查询模组、创建 ISP。
    MI_SNR_PlaneInfo_t plane{};
    if (MI_SNR_GetPlaneInfo(0, 0, &plane) != MI_SUCCESS) {
        LOGD("308G ISP: query Sensor 0 failed; initialize Sensor/VIF first");
        return hal::CONTROL_INVALID_STATE;
    }
    const bool ts_module = std::strncmp(reinterpret_cast<const char*>(plane.s8SensorName),
                                       "TS_GC50D1_MIPI", sizeof(plane.s8SensorName)) == 0;
    const char* iq_file = ts_module ? "/customer/iqfile/GC50D1_TS.bin"
                                    : "/customer/iqfile/GC50D1.bin";
    // 不把缺少 IQ 的情况推迟到后台线程，也不悄悄换成另一个模组的 IQ。
    std::ifstream iq(iq_file, std::ios::binary);
    if (!iq.good()) {
        LOGD("308G ISP: IQ file unavailable: %s", iq_file);
        return hal::CONTROL_INVALID_STATE;
    }
    // 在 ISP 统一校正方向，让所有下游节点使用同一方向的图像。
    auto isp = bsp_308g::preview_isp::create("hal308_isp", 0, {0}, iq_file,
                                          sv::sv_isp::rotate_180);
    if (!isp) {
        LOGD("308G ISP: creation failed");
        return hal::CONTROL_INVALID_STATE;
    }
    // 服务为进程级静态实例，生命周期覆盖 ISP 及其校准线程。
    isp->set_calibrate_interface(bsp_308g::calibrate_service::get_instance());
    if (!isp->get_inport(0)) { return hal::CONTROL_INVALID_STATE; }
    m_bsp = std::move(isp);
    LOGD("308G ISP: initialized, IQ=%s", iq_file);
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_isp::deinit()
{
    if (m_running) { return hal::CONTROL_INVALID_STATE; }
    if (!m_bsp) { return hal::CONTROL_OK; }
    if (!m_prepared_input.expired() || m_bsp->get_inport(0)->is_connected()) { return hal::CONTROL_INVALID_STATE; }
    for (std::uint32_t index = 0; index < 3; ++index) {
        const auto port = m_bsp->get_outport(index);
        if (port && port->is_connected()) { return hal::CONTROL_INVALID_STATE; }
    }
    // sv_isp 析构先 join 加载/校准线程，再销毁 channel/device。
    m_bsp.reset();
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_isp::check_start() const
{
    if (!m_bsp) { return hal::CONTROL_INVALID_STATE; }
    const auto input = m_bsp->get_inport(0);
    if (!input || m_prepared_input.expired() || input->get_fps() <= 0) {
        return hal::CONTROL_INVALID_STATE;
    }
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_isp::start()
{
    if (m_running) { return hal::CONTROL_OK; }
    const auto status = check_start();
    if (status != 0) { return status; }
    if (!m_bsp->start()) {
        return hal::CONTROL_INVALID_STATE;
    }
    // 这里只表示已发起启动，IQ/校准仍由 BSP 异步完成。
    // 不在这里等待，否则会阻塞 HAL 随后启动上游 Sensor。
    m_running = true;
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_isp::stop()
{
    if (!m_running) { return hal::CONTROL_OK; }
    if (!m_bsp->stop()) { return hal::CONTROL_INVALID_STATE; }
    m_running = false;
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_isp::start_with(sigma_308_element_control&)
{
    // 本地 BSP 提供公开且有返回值的启停接口，无需借用 graph 的访问权限。
    return start();
}

std::int8_t sigma_308_isp::stop_with(sigma_308_element_control&)
{
    return stop();
}

bool sigma_308_isp::prepare_input(
    std::uint32_t index, const std::shared_ptr<sv::sv_port_out>& upstream)
{
    if (index != 0 || !m_bsp || m_running || !upstream || !m_prepared_input.expired()) {
        return false;
    }
    const auto input = m_bsp->get_inport(0);
    const auto media = upstream->get_mediainfo();
    if (!input || input->is_connected() || !media || media->v.rc.w <= 0 ||
        media->v.rc.h <= 0 || upstream->get_fps() <= 0) { return false; }
    // 当前 ISP 固定旋转 180 度，不交换宽高、不裁切。
    // 为后级准备提供配置值，不宣称硬件已绑定或已有图像。
    for (unsigned port = 0; port < 3; ++port) {
        const auto output = m_bsp->get_outport(port);
        if (!output || !output->set_mediainfo(*media)) { return false; }
        output->set_fps(upstream->get_fps());
    }
    input->set_fps_from_up_element(upstream->get_fps());
    m_prepared_input = upstream;
    return true;
}

bool sigma_308_isp::release_input(
    std::uint32_t index, const std::shared_ptr<sv::sv_port_out>& upstream)
{
    if (index != 0 || !m_bsp || m_running || m_prepared_input.lock() != upstream ||
        m_bsp->get_inport(0)->is_connected()) { return false; }
    for (unsigned port = 0; port < 3; ++port) {
        const auto output = m_bsp->get_outport(port);
        if (output && output->is_connected()) { return false; }
    }
    m_prepared_input.reset();
    m_bsp->get_inport(0)->set_fps_from_up_element(0);
    return true;
}

bool sigma_308_isp::get_input_endpoint(std::uint32_t index, bsp_308g::input_endpoint& endpoint) const
{
    if (index != 0 || !m_bsp || m_running) { return false; }
    // 与 SEE0115 VIF -> ISP 的绑定方式一致；没有软件 RAW 注入能力。
    endpoint = {m_bsp, index, true, false, E_MI_SYS_BIND_TYPE_REALTIME};
    return true;
}

std::int32_t sigma_308_isp::get_input_media_info(std::uint32_t index, hal::media_info& info) const
{
    if (index != 0) { return hal::CONTROL_INVALID_ARGUMENT; }
    if (!m_bsp) { return hal::CONTROL_INVALID_STATE; }
    const auto port = m_bsp->get_inport(index);
    const auto upstream = m_prepared_input.lock();
    if (!port || !upstream) { return hal::CONTROL_INVALID_STATE; }
    const auto media = upstream->get_mediainfo();
    if (!media || media->v.rc.w <= 0 || media->v.rc.h <= 0 || port->get_fps() <= 0) {
        return hal::CONTROL_INVALID_STATE;
    }
    // 输入沿用 VIF 的 Bayer RAW；HAL 尚未定义 RAW 位深和 Bayer 排列。
    info = {static_cast<std::uint32_t>(media->v.rc.w),
            static_cast<std::uint32_t>(media->v.rc.h), hal::pixel_format::UNKNOWN,
            static_cast<std::uint32_t>(port->get_fps()), 1};
    return hal::CONTROL_OK;
}

std::int32_t sigma_308_isp::get_output_media_info(std::uint32_t index, hal::media_info& info) const
{
    if (index >= 3) { return hal::CONTROL_INVALID_ARGUMENT; }
    if (!m_bsp) { return hal::CONTROL_INVALID_STATE; }
    if (m_prepared_input.expired()) { return hal::CONTROL_INVALID_STATE; }
    const auto port = m_bsp->get_outport(index);
    const auto media = port ? port->get_mediainfo() : nullptr;
    if (!media || media->v.rc.w <= 0 || media->v.rc.h <= 0 || port->get_fps() <= 0) {
        return hal::CONTROL_INVALID_STATE;
    }
    // sv_isp::enable_out_port 固定配置 YUV_SEMIPLANAR_420（NV12）。
    // 宽高取 BSP 当前输出口，不能把输入格式直接当作输出格式。
    info = {static_cast<std::uint32_t>(media->v.rc.w),
            static_cast<std::uint32_t>(media->v.rc.h), hal::pixel_format::NV12,
            static_cast<std::uint32_t>(port->get_fps()), 1};
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_isp::connect_next(hal::node& next, std::uint32_t out, std::uint32_t in)
{
    if (!m_bsp || m_running) { return hal::CONTROL_INVALID_STATE; }
    if (out >= 3) { return hal::CONTROL_INVALID_ARGUMENT; }
    if (m_prepared_input.expired()) { return hal::CONTROL_INVALID_STATE; }
    const auto* endpoint = dynamic_cast<const sigma_308_endpoint*>(&next);
    bsp_308g::input_endpoint target;
    if (!endpoint || !endpoint->get_input_endpoint(in, target) || !target.hardware_binding) {
        return hal::CONTROL_UNSUPPORTED;
    }
    if (!target.element) { return hal::CONTROL_INVALID_STATE; }
    const auto input = target.element->get_inport(target.port);
    if (!input || input->is_connected()) { return hal::CONTROL_INVALID_STATE; }
    return m_bsp->connect_next(target.element, out, target.port, target.bind_type)
        ? hal::CONTROL_OK : hal::CONTROL_INVALID_STATE;
}

std::int8_t sigma_308_isp::disconnect_next(hal::node& next, std::uint32_t out, std::uint32_t in)
{
    if (!m_bsp || m_running) { return hal::CONTROL_INVALID_STATE; }
    if (out >= 3) { return hal::CONTROL_INVALID_ARGUMENT; }
    const auto* endpoint = dynamic_cast<const sigma_308_endpoint*>(&next);
    bsp_308g::input_endpoint target;
    if (!endpoint || !endpoint->get_input_endpoint(in, target) || !target.element) {
        return hal::CONTROL_UNSUPPORTED;
    }
    const auto input = target.element->get_inport(target.port);
    if (!input || input->m_connect_port.lock() != m_bsp->get_outport(out)) {
        return hal::CONTROL_INVALID_STATE;
    }
    target.element->disconnect_inport(target.port);
    return input->is_connected() ? hal::CONTROL_INVALID_STATE : hal::CONTROL_OK;
}

}

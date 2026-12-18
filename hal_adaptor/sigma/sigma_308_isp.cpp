#include "utils/logging.h"
#include "sigma_308_isp.h"
#include "utils/reconfiguration_timing.h"
#include "sigma_308_element_control.h"
#include "bsp/308g/preview_isp.h"
#include "bsp/308g/calibration/calibrate_service.h"
#include "mi_sensor.h"
#include <algorithm>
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
        SV_LOG_ERROR("adaptor.isp", "308G ISP: query Sensor 0 failed; initialize Sensor/VIF first");
        return hal::CONTROL_INVALID_STATE;
    }
    const bool ts_module = std::strncmp(reinterpret_cast<const char*>(plane.s8SensorName),
                                       "TS_GC50D1_MIPI", sizeof(plane.s8SensorName)) == 0;
    const char* iq_file = ts_module ? "/customer/iqfile/GC50D1_TS.bin"
                                    : "/customer/iqfile/GC50D1.bin";
    // 不把缺少 IQ 的情况推迟到后台线程，也不悄悄换成另一个模组的 IQ。
    std::ifstream iq(iq_file, std::ios::binary);
    if (!iq.good()) {
        SV_LOG_ERROR("adaptor.isp", "308G ISP: IQ file unavailable: %s", iq_file);
        return hal::CONTROL_INVALID_STATE;
    }
    // 公共ISP不做屏幕安装补偿；仅预览SCL输出口配置mirror+flip。
    auto isp = bsp_308g::preview_isp::create("hal308_isp", 0, {0}, iq_file,
                                          sv::sv_isp::rotate_none);
    if (!isp) {
        SV_LOG_ERROR("adaptor.isp", "308G ISP: creation failed");
        return hal::CONTROL_INVALID_STATE;
    }
    // 服务为进程级静态实例，生命周期覆盖 ISP 及其校准线程。
    isp->set_calibrate_interface(bsp_308g::calibrate_service::get_instance());
    if (!isp->get_inport(0)) { return hal::CONTROL_INVALID_STATE; }
    m_bsp = std::move(isp);
    SV_LOG_INFO("adaptor.isp", "308G ISP: initialized, IQ=%s", iq_file);
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_isp::deinit()
{
    if (m_running) { return hal::CONTROL_INVALID_STATE; }
    if (!m_bsp) { return hal::CONTROL_OK; }
    if (!m_connections.empty() || !m_prepared_input.expired() || m_bsp->get_inport(0)->is_connected()) { return hal::CONTROL_INVALID_STATE; }
    for (const auto& output : m_outputs) {
        if (output.second->is_connected()) { return hal::CONTROL_INVALID_STATE; }
    }
    // sv_isp 析构先 join 加载/校准线程，再销毁 channel/device。
    m_outputs.clear();
    m_bsp.reset();
    m_input_calibration_pending = false;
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

std::int8_t sigma_308_isp::complete_input_binding(std::uint32_t index)
{
    if (index != 0 || !m_bsp || !m_running) { return hal::CONTROL_INVALID_STATE; }
    const auto input = m_bsp->get_inport(index);
    if (!input || !input->is_connected()) { return hal::CONTROL_INVALID_STATE; }
    // 首次出流由原IQ加载线程完成加载和校准；stop已等待线程结束。
    // 已加载的ISP通道重新接入Sensor后，仅更新Shading/ALSC，不重载IQ，
    // 不调用initISP。原接口内部与IQ加载共用校正锁。
    if (!m_input_calibration_pending) { return hal::CONTROL_OK; }
    if (!m_bsp->is_bin_loaded()) { return hal::CONTROL_INVALID_STATE; }
    sv_utils::reconfiguration_timing timing("isp_input_calibration_total");
    int result;
    {
        sv_utils::reconfiguration_timing stage("isp_recalibrate_shading");
        result = stage.finish(m_bsp->recalibrate_shading());
    }
    SV_LOG_AT(result == 0 ? sv_log::level::debug : sv_log::level::error, "adaptor.isp",
              "308G ISP: retained channel shading recalibration result=%d", result);
    if (result != 0) { return static_cast<std::int8_t>(timing.finish(hal::CONTROL_INVALID_STATE)); }
    // 沿用首次校正后的曝光时间约束，但不重复initISP或覆盖其他效果设置。
    constexpr std::uint32_t kMicrosecondsPerSecond = 1000000;
    constexpr std::uint32_t kMinimumExposureUs = 100;
    const auto fps = input->get_fps();
    if (fps <= 0 || m_bsp->SetExposureTimeRange(kMinimumExposureUs, kMicrosecondsPerSecond / fps) != 0) {
        return static_cast<std::int8_t>(timing.finish(hal::CONTROL_INVALID_STATE));
    }
    m_input_calibration_pending = false;
    return static_cast<std::int8_t>(timing.finish(hal::CONTROL_OK));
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
    input->set_fps_from_up_element(upstream->get_fps());
    m_prepared_input = upstream;
    m_input_calibration_pending = m_bsp->is_bin_loaded();
    return true;
}

bool sigma_308_isp::release_input(
    std::uint32_t index, const std::shared_ptr<sv::sv_port_out>& upstream)
{
    if (index != 0 || !m_bsp || m_running || m_prepared_input.lock() != upstream ||
        m_bsp->get_inport(0)->is_connected()) { return false; }
    if (!m_connections.empty()) { return false; }
    for (const auto& output : m_outputs) {
        if (output.second->is_connected() || output.second->get_enable()) { return false; }
    }
    m_outputs.clear();
    m_prepared_input.reset();
    m_input_calibration_pending = false;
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
    if (index >= kOutputCount) { return hal::CONTROL_INVALID_ARGUMENT; }
    if (!m_bsp) { return hal::CONTROL_INVALID_STATE; }
    if (m_prepared_input.expired()) { return hal::CONTROL_INVALID_STATE; }
    const auto found = m_outputs.find(index);
    if (found == m_outputs.end() || !has_output_users(index)) {
        return hal::CONTROL_INVALID_STATE;
    }
    const auto& port = found->second;
    const auto media = port->get_mediainfo();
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

bool sigma_308_isp::prepare_output(std::uint32_t index)
{
    // 同一输出口的多个消费者共享规格，不能每次连接都覆盖已有配置。
    if (m_outputs.count(index)) { return true; }
    const auto upstream = m_prepared_input.lock();
    const auto media = upstream ? upstream->get_mediainfo() : nullptr;
    if (!media || media->v.rc.w <= 0 || media->v.rc.h <= 0 || upstream->get_fps() <= 0) {
        return false;
    }
    const auto output = m_bsp->get_outport(index);
    if (!output) { return false; }
    // 当前ISP不旋转、不裁切。这里只计算本次使用的端口，
    // 后续独立裁切/缩放须在此按该口配置计算，不能统一复制所有输出。
    sv::sv_mediainfo result{};
    result.v.rc.w = media->v.rc.w;
    result.v.rc.h = media->v.rc.h;
    if (!output->set_mediainfo(result)) { return false; }
    output->set_fps(upstream->get_fps());
    m_outputs.emplace(index, output);
    return true;
}

bool sigma_308_isp::has_output_users(std::uint32_t index) const
{
    return std::any_of(m_connections.begin(), m_connections.end(),
        [index](const output_connection& connection) { return connection.output == index; });
}

std::int8_t sigma_308_isp::connect_next(hal::node& next, std::uint32_t out, std::uint32_t in)
{
    if (!m_bsp || m_prepared_input.expired()) { return hal::CONTROL_INVALID_STATE; }
    if (out >= kOutputCount) { return hal::CONTROL_INVALID_ARGUMENT; }
    auto* endpoint = dynamic_cast<sigma_308_endpoint*>(&next);
    bsp_308g::input_endpoint target;
    if (!endpoint || !endpoint->get_input_endpoint(in, target) || !target.hardware_binding) {
        return hal::CONTROL_UNSUPPORTED;
    }
    if (!target.element) { return hal::CONTROL_INVALID_STATE; }
    for (const auto& connection : m_connections) {
        if (connection.downstream == &next && connection.input == in) {
            return connection.output == out ? hal::CONTROL_OK : hal::CONTROL_INVALID_STATE;
        }
    }
    // 运行中仅准备空闲输出口；不改动已有消费者所在口的规格或绑定。
    if (m_running && has_output_users(out)) { return hal::CONTROL_WOULD_BLOCK; }
    const auto input = target.element->get_inport(target.port);
    if (!input || input->is_connected()) { return hal::CONTROL_INVALID_STATE; }
    if (!prepare_output(out)) { return hal::CONTROL_INVALID_STATE; }
    m_connections.push_back({&next, out, in});
    try {
        if (!endpoint->prepare_input(in, m_outputs.at(out))) {
            m_connections.pop_back();
            if (!has_output_users(out)) { m_outputs.erase(out); }
            return hal::CONTROL_UNSUPPORTED;
        }
    } catch (...) {
        m_connections.pop_back();
        if (!has_output_users(out)) { m_outputs.erase(out); }
        throw;
    }
    // 只登记规格和连接。即使 ISP 已运行，也不在 prepare 向新分支送帧。
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_isp::disconnect_next(hal::node& next, std::uint32_t out, std::uint32_t in)
{
    if (!m_bsp) { return hal::CONTROL_INVALID_STATE; }
    if (out >= kOutputCount) { return hal::CONTROL_INVALID_ARGUMENT; }
    auto* endpoint = dynamic_cast<sigma_308_endpoint*>(&next);
    const auto found = std::find_if(m_connections.begin(), m_connections.end(),
        [&](const output_connection& connection) {
            return connection.downstream == &next && connection.output == out && connection.input == in;
        });
    const auto output = m_outputs.find(out);
    if (!endpoint || found == m_connections.end() || output == m_outputs.end()) {
        return hal::CONTROL_INVALID_STATE;
    }
    // 接收端必须已经停止；由它清理实际绑定及本口登记，不停止公共 ISP。
    if (!endpoint->release_input(in, output->second)) { return hal::CONTROL_INVALID_STATE; }
    m_connections.erase(found);
    if (!has_output_users(out)) { m_outputs.erase(output); }
    return hal::CONTROL_OK;
}

}

namespace hal_adaptor {
int sigma_308_isp::query_exposure(hal::exposure_status& value) const
{
    if (!m_bsp || !m_running) { return hal::CONTROL_INVALID_STATE; }
    if (!m_bsp->is_bin_loaded() || m_input_calibration_pending) { return hal::CONTROL_WOULD_BLOCK; }
    const auto input = m_bsp->get_inport(0);
    if (!input || input->get_fps() <= 0) { return hal::CONTROL_INVALID_STATE; }
    hal::exposure_status result;
    if (m_bsp->query_exposure(result.automatic, result.time_us) != 0) { return hal::CONTROL_IO_ERROR; }
    // 本项目30fps链路的可设置范围；对齐UVC的100us步进，禁止超过一帧。
    result.minimum_us = 100;
    result.maximum_us = (1000000u / input->get_fps() / 100u) * 100u;
    value = result;
    return hal::CONTROL_OK;
}
int sigma_308_isp::set_auto_exposure(bool automatic)
{
    hal::exposure_status current;
    const int status = query_exposure(current);
    if (status != 0) { return status; }
    return m_bsp->set_auto_exposure(automatic) == 0 ? hal::CONTROL_OK : hal::CONTROL_IO_ERROR;
}
int sigma_308_isp::set_exposure_time(std::uint32_t us)
{
    hal::exposure_status current;
    const int status = query_exposure(current);
    if (status != 0) { return status; }
    if (current.automatic) { return hal::CONTROL_INVALID_STATE; }
    if (us < current.minimum_us || us > current.maximum_us || us % 100) { return hal::CONTROL_INVALID_ARGUMENT; }
    return m_bsp->set_exposure_time(us) == 0 ? hal::CONTROL_OK : hal::CONTROL_IO_ERROR;
}
}

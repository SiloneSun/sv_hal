#include "utils/logging.h"
#include "sigma_308_sensor.h"
#include "sigma_308_element_control.h"
#include "bsp/308g/sensor_modes.h"
#include "sv_vif.h"
#include <algorithm>
#include <utility>
#include <chrono>

namespace hal_adaptor {

std::int32_t sigma_308_sensor::get_supported_modes(std::vector<hal::sensor_mode>& modes) const
{
    std::lock_guard<std::mutex> lock(m_state_mutex);
    std::vector<bsp_308g::sensor_mode> platform_modes;
    if (!bsp_308g::query_sensor_modes(0, platform_modes)) { return hal::CONTROL_INVALID_STATE; }
    std::vector<hal::sensor_mode> result;
    for (const auto& value : platform_modes) {
        // 同规格的 SDK 变体只向 HAL 报告一次；设置时按 SDK 顺序选择首项。
        const auto duplicate = std::any_of(result.begin(), result.end(), [&](const hal::sensor_mode& mode) {
            return mode.width == value.width && mode.height == value.height && mode.fps_num == value.fps;
        });
        if (!duplicate) { result.push_back({value.width, value.height, value.fps, 1}); }
    }
    modes = std::move(result);
    return hal::CONTROL_OK;
}

std::int32_t sigma_308_sensor::set_mode(const hal::sensor_mode& mode)
{
    std::lock_guard<std::mutex> lock(m_state_mutex);
    if (m_running || m_mode_uncertain || !m_connections.empty()) { return hal::CONTROL_INVALID_STATE; }
    if (!mode.width || !mode.height || !mode.fps_num || !mode.fps_den) {
        return hal::CONTROL_INVALID_ARGUMENT;
    }
    std::vector<bsp_308g::sensor_mode> modes;
    if (!bsp_308g::query_sensor_modes(0, modes)) { return hal::CONTROL_INVALID_STATE; }
    for (const auto& candidate : modes) {
        if (candidate.width == mode.width && candidate.height == mode.height &&
            std::uint64_t(candidate.fps) * mode.fps_den == mode.fps_num) {
            if (m_bsp) {
                if (!source_is_detached()) { return hal::CONTROL_INVALID_STATE; }
                if (candidate.index == m_resolution_index && candidate.fps == m_fps) {
                    m_mode_uncertain = !bsp_308g::sensor_mode_matches(0, candidate);
                    return m_mode_uncertain ? hal::CONTROL_INVALID_STATE : hal::CONTROL_OK;
                }
                return reconfigure_mode(candidate.index, candidate.fps);
            }
            m_resolution_index = candidate.index;
            m_fps = candidate.fps;
            return hal::CONTROL_OK;
        }
    }
    return hal::CONTROL_UNSUPPORTED;
}

std::int32_t sigma_308_sensor::query_selected_mode(hal::sensor_mode& mode) const
{
    std::vector<bsp_308g::sensor_mode> modes;
    if (!bsp_308g::query_sensor_modes(0, modes)) { return hal::CONTROL_INVALID_STATE; }
    for (const auto& value : modes) {
        if (value.index == m_resolution_index && value.fps == m_fps) {
            mode = {value.width, value.height, value.fps, 1};
            return hal::CONTROL_OK;
        }
    }
    return hal::CONTROL_UNSUPPORTED;
}

std::int32_t sigma_308_sensor::get_mode(hal::sensor_mode& mode) const
{
    std::lock_guard<std::mutex> lock(m_state_mutex);
    if (m_mode_uncertain) { return hal::CONTROL_INVALID_STATE; }
    return query_selected_mode(mode);
}

bool sigma_308_sensor::source_is_detached() const
{
    if (!m_bsp || m_bsp.use_count() != 1 || !m_connections.empty()) { return false; }
    const auto port = m_bsp->get_outport(0);
    return port && !port->is_connected() && !port->get_enable();
}

std::int32_t sigma_308_sensor::reconfigure_mode(std::uint32_t index, std::uint32_t fps)
{
    const auto previous_index = m_resolution_index;
    const auto previous_fps = m_fps;
    std::vector<bsp_308g::sensor_mode> modes;
    if (!bsp_308g::query_sensor_modes(0, modes)) { return hal::CONTROL_INVALID_STATE; }
    const auto target = std::find_if(modes.begin(), modes.end(), [index, fps](const bsp_308g::sensor_mode& mode) {
        return mode.index == index && mode.fps == fps;
    });
    const auto previous = std::find_if(modes.begin(), modes.end(), [previous_index, previous_fps](const bsp_308g::sensor_mode& mode) {
        return mode.index == previous_index && mode.fps == previous_fps;
    });
    if (target == modes.end() || previous == modes.end()) { return hal::CONTROL_UNSUPPORTED; }
    // 已持状态锁并确认无连接；保留 VIF/group/Sensor 实例，不重新申请硬件对象。
    m_mode_uncertain = true;
    bool changed = false;
    try { changed = bsp_308g::configure_stopped_vif(m_bsp, 0, *target); }
    catch (...) { SV_LOG_ERROR("adaptor.sensor", "308G sensor: exception while applying requested mode"); }
    if (changed) {
        m_resolution_index = index;
        m_fps = fps;
        m_mode_uncertain = false;
        SV_LOG_INFO("adaptor.sensor", "308G sensor: mode changed in place, index=%u, %ux%u, fps=%u", index,
             target->width, target->height, fps);
        return hal::CONTROL_OK;
    }
    // 原 set_resolution 可能 Disable 成功后失败；旧编号不变也不能证明
    // Sensor 仍开启。不用“相同编号跳过”的接口恢复，异常时重建旧源兜底。
    m_bsp.reset();
    std::int8_t restored = hal::CONTROL_INVALID_STATE;
    try { restored = init_inner(); }
    catch (...) { SV_LOG_ERROR("adaptor.sensor", "308G sensor: exception while restoring previous mode"); }
    m_mode_uncertain = restored != hal::CONTROL_OK;
    SV_LOG_AT(restored == 0 ? sv_log::level::warn : sv_log::level::error, "adaptor.sensor",
              "308G sensor: in-place mode change failed; old-mode rebuild status=%d", restored);
    return hal::CONTROL_INVALID_STATE;
}

sigma_308_sensor::~sigma_308_sensor()
{
    stop();
}

std::int8_t sigma_308_sensor::init()
{
    std::lock_guard<std::mutex> lock(m_state_mutex);
    if (m_mode_uncertain) { return hal::CONTROL_INVALID_STATE; }
    return init_inner();
}

std::int8_t sigma_308_sensor::init_inner()
{
    if (m_bsp) { return hal::CONTROL_OK; }
    hal::sensor_mode selected;
    const auto queried = query_selected_mode(selected);
    if (queried != hal::CONTROL_OK) { return static_cast<std::int8_t>(queried); }

    // get_instance 已完成 VIF 初始化，不能再次调用 init()。
    auto vif = sv::sv_vif::get_instance("hal308_vif", {0}, 0, true,
                                         static_cast<int>(m_resolution_index));
    if (!vif) {
        SV_LOG_ERROR("adaptor.sensor", "308G sensor: failed to create VIF");
        return hal::CONTROL_INVALID_STATE;
    }
    if (!vif->set_fps(static_cast<int>(m_fps))) {
        SV_LOG_ERROR("adaptor.sensor", "308G sensor: failed to set fps=%u", m_fps);
        return hal::CONTROL_INVALID_STATE;
    }
    auto port = vif->get_outport(0);
    if (!port || !port->set_depth(0, 3)) {
        SV_LOG_ERROR("adaptor.sensor", "308G sensor: failed to configure VIF output depth");
        return hal::CONTROL_INVALID_STATE;
    }
    const auto media = port->get_mediainfo();
    const auto& modes = vif->get_resolution_list();
    if (vif->get_cur_resolution_idx() != static_cast<int>(m_resolution_index) ||
        m_resolution_index >= modes.size()) {
        SV_LOG_ERROR("adaptor.sensor", "308G sensor: VIF mode index does not match selected mode");
        return hal::CONTROL_INVALID_STATE;
    }
    const auto& mode = modes[m_resolution_index];
    // Sensor 档位宽高是输出尺寸；原 sv_vif 的端口元数据使用 ROI 尺寸。
    // 分别核对两者，不把 ROI 当成 Sensor 输出，也不改写底层端口描述。
    if (mode.stOutputSize.u16Width != selected.width ||
        mode.stOutputSize.u16Height != selected.height ||
        !media || media->v.rc.w != mode.stCropRect.u16Width ||
        media->v.rc.h != mode.stCropRect.u16Height ||
        port->get_fps() != static_cast<int>(m_fps)) {
        SV_LOG_ERROR("adaptor.sensor", "308G sensor: Sensor mode or VIF metadata mismatch");
        return hal::CONTROL_INVALID_STATE;
    }
    if (!bsp_308g::sensor_mode_matches(0, {m_resolution_index, selected.width, selected.height, m_fps}) ||
        port->get_enable() || port->is_connected()) {
        SV_LOG_ERROR("adaptor.sensor", "308G sensor: actual mode/fps mismatch or new VIF output is not idle");
        return hal::CONTROL_INVALID_STATE;
    }
    m_bsp = std::move(vif);
    SV_LOG_INFO("adaptor.sensor", "308G sensor: selected mode=%u, %ux%u, fps=%u", m_resolution_index,
         selected.width, selected.height, m_fps);
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_sensor::deinit()
{
    std::lock_guard<std::mutex> lock(m_state_mutex);
    if (m_running || !m_connections.empty()) { return hal::CONTROL_INVALID_STATE; }
    if (!m_bsp) {
        m_mode_uncertain = false;
        return hal::CONTROL_OK;
    }
    const auto port = m_bsp->get_outport(0);
    if (port && port->is_connected()) { return hal::CONTROL_INVALID_STATE; }
    // sv_vif 的析构负责清理 port、VIF device 和关联的 group/sensor。
    m_bsp.reset();
    m_mode_uncertain = false;
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_sensor::start()
{
    std::lock_guard<std::mutex> lock(m_state_mutex);
    return start_inner(nullptr);
}

std::int8_t sigma_308_sensor::stop()
{
    std::lock_guard<std::mutex> lock(m_state_mutex);
    return stop_inner(nullptr);
}

std::int8_t sigma_308_sensor::start_with(sigma_308_element_control& control)
{
    std::lock_guard<std::mutex> lock(m_state_mutex);
    return start_inner(&control);
}

std::int8_t sigma_308_sensor::stop_with(sigma_308_element_control& control)
{
    std::lock_guard<std::mutex> lock(m_state_mutex);
    return stop_inner(&control);
}

std::int8_t sigma_308_sensor::start_inner(sigma_308_element_control* control)
{
    if (m_mode_uncertain || !m_bsp || m_connections.empty()) { return hal::CONTROL_INVALID_STATE; }
    if (m_running) { return hal::CONTROL_OK; }
    try {
        for (const auto& connection : m_connections) {
            const auto input = connection.target.element->get_inport(connection.target.port);
            const bool already_bound = input && input->m_connect_port.lock() == m_bsp->get_outport(0);
            if (!already_bound && (!input || input->is_connected() ||
                !m_bsp->connect_next(connection.target.element, 0, connection.target.port,
                                     connection.target.bind_type))) {
                // connect 可能已使能输出。先让原 VIF 进入 started 状态，
                // 才能复用它带 m_started 检查的 stop 来关闭源头。
                enable_source(control);
                stop_inner(control);
                return hal::CONTROL_INVALID_STATE;
            }
            // 同一绑定在失败后重试时，VIF输出可能已被stop关闭；先恢复源，
            // 再尝试尚未完成的校正，避免在停流输入上等待校正参数。
            enable_source(control);
            auto* endpoint = dynamic_cast<sigma_308_endpoint*>(connection.downstream);
            if (!endpoint || endpoint->complete_input_binding(connection.input) != hal::CONTROL_OK) {
                // 实际绑定已由原框架登记，保留它供后续恢复/释放，不伪装绑定失败。
                enable_source(control);
                stop_inner(control);
                return hal::CONTROL_INVALID_STATE;
            }
        }
    } catch (...) {
        enable_source(control);
        stop_inner(control);
        throw;
    }
    // 首次由 connect 配置/使能输出，再调用原 start；再次启动时复用绑定，
    // 由 VIF 自己恢复此前 stop 关闭的输出，不让 ISP 操作上游硬件。
    enable_source(control);
    // sv_graph 不透传 VIF start/stop 的硬件错误，沿用原库日志反馈。
    return hal::CONTROL_OK;
}

void sigma_308_sensor::enable_source(sigma_308_element_control* control)
{
    if (control) { control->start_one(m_bsp); }
    else { sigma_308_start_element(m_bsp); }
    m_running = true;
    return;
}

std::int8_t sigma_308_sensor::stop_inner(sigma_308_element_control* control)
{
    if (!m_running) { return hal::CONTROL_OK; }
    const auto monotonic_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    SV_LOG_INFO("adaptor.sensor", "308G sensor: stop_begin mono_ms=%lld mode=%u fps=%u",
         static_cast<long long>(monotonic_ms), m_resolution_index, m_fps);
    if (control) { control->stop_one(m_bsp); }
    else { sigma_308_stop_element(m_bsp); }
    m_running = false;
    // 保留实际绑定及端口 fps；此时 ISP 的 IQ 线程可能仍在读取端口信息。
    // 再次 start 复用绑定；最后一次 release 才拆除。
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
    std::lock_guard<std::mutex> lock(m_state_mutex);
    if (index != 0) { return hal::CONTROL_INVALID_ARGUMENT; }
    if (m_mode_uncertain || !m_bsp) { return hal::CONTROL_INVALID_STATE; }
    const auto port = m_bsp->get_outport(index);
    const auto media = port ? port->get_mediainfo() : nullptr;
    if (!media || media->v.rc.w <= 0 || media->v.rc.h <= 0 || port->get_fps() <= 0) {
        return hal::CONTROL_INVALID_STATE;
    }
    SV_LOG_DEBUG("adaptor.sensor", "308G sensor: output[%u] media info: %dx%d, format=UNKNOWN (Bayer RAW), fps=%d/1",
         index, media->v.rc.w, media->v.rc.h, port->get_fps());

    // 当前 HAL 枚举只有 I420，不能把 VIF 的 Bayer RAW 错报为 I420。
    // 待明确 RAW 位深等通用格式定义后，再补充精确格式转换。
    info = {static_cast<std::uint32_t>(media->v.rc.w),
            static_cast<std::uint32_t>(media->v.rc.h), hal::pixel_format::UNKNOWN,
            static_cast<std::uint32_t>(port->get_fps()), 1};
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_sensor::connect_next(hal::node& next, std::uint32_t out, std::uint32_t in)
{
    std::lock_guard<std::mutex> lock(m_state_mutex);
    if (m_mode_uncertain || !m_bsp || m_running) { return hal::CONTROL_INVALID_STATE; }
    if (out != 0) { return hal::CONTROL_INVALID_ARGUMENT; }
    auto* endpoint = dynamic_cast<sigma_308_endpoint*>(&next);
    bsp_308g::input_endpoint target;
    if (!endpoint || !endpoint->get_input_endpoint(in, target) || !target.hardware_binding) {
        return hal::CONTROL_UNSUPPORTED;
    }
    if (!target.element || target.port >= static_cast<std::uint32_t>(target.element->get_inport_count())) {
        return hal::CONTROL_INVALID_ARGUMENT;
    }
    for (const auto& connection : m_connections) {
        if (connection.downstream == &next && connection.input == in) { return hal::CONTROL_OK; }
    }
    // 先分配登记空间，再交给下游准备规格；失败不留下半条逻辑连接。
    m_connections.push_back({&next, in, target});
    try {
        if (!endpoint->prepare_input(in, m_bsp->get_outport(out))) {
            m_connections.pop_back();
            return hal::CONTROL_INVALID_STATE;
        }
    } catch (...) {
        m_connections.pop_back();
        throw;
    }
    // 不调用 sv_vif::connect_next：此时不使能 VIF 输出、不建立硬件绑定。
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_sensor::disconnect_next(hal::node& next, std::uint32_t out, std::uint32_t in)
{
    std::lock_guard<std::mutex> lock(m_state_mutex);
    if (!m_bsp || m_running) { return hal::CONTROL_INVALID_STATE; }
    if (out != 0) { return hal::CONTROL_INVALID_ARGUMENT; }
    auto* endpoint = dynamic_cast<sigma_308_endpoint*>(&next);
    const auto found = std::find_if(m_connections.begin(), m_connections.end(),
        [&](const output_connection& connection) {
            return connection.downstream == &next && connection.input == in;
        });
    if (!endpoint || found == m_connections.end()) { return hal::CONTROL_INVALID_STATE; }
    const auto input = found->target.element->get_inport(found->target.port);
    if (!input) { return hal::CONTROL_INVALID_STATE; }
    if (input->is_connected()) {
        if (input->m_connect_port.lock() != m_bsp->get_outport(out)) {
            return hal::CONTROL_INVALID_STATE;
        }
        // release 在下游停止、IQ 线程退出后执行；原库解绑错误透传限制仍存在。
        found->target.element->disconnect_inport(found->target.port);
        if (input->is_connected()) { return hal::CONTROL_INVALID_STATE; }
    }
    if (!endpoint->release_input(in, m_bsp->get_outport(out))) {
        return hal::CONTROL_INVALID_STATE;
    }
    m_connections.erase(found);
    return hal::CONTROL_OK;
}

}

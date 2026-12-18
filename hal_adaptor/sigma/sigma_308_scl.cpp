#include "utils/logging.h"
#include "sigma_308_scl.h"
#include "sigma_308_element_control.h"
#include "bsp/308g/nv12_pull.h"
#include "bsp/308g/scl_output.h"
#include "bsp/308g/scl_instance.h"
#include "sv_scl.h"
#include <utility>

namespace hal_adaptor {
namespace {
constexpr std::uint32_t kRealtimeOutputCount = 2;
constexpr std::uint32_t kRdmaOutputCount = 1;
constexpr std::uint32_t kRealtimeHwscl2Port = 1;
// 本板屏幕安装方向补偿，仅用于预览分支（realtime SCL输出口1）。
constexpr std::uint32_t kPreviewPresentationPort = 1;

std::uint32_t output_count(hal::node_id id)
{
    if (id == kRealtimeSclId) { return kRealtimeOutputCount; }
    if (id == kRdmaSclId) { return kRdmaOutputCount; }
    return 0;
}
}

sigma_308_scl::sigma_308_scl(hal::node_id id)
    : hal_scl(1, output_count(id)), m_id(id), m_output_count(output_count(id)) {}

std::int32_t sigma_308_scl::get_output_capabilities(
    std::uint32_t port, hal::scl_output_capabilities& capabilities) const
{
    if (port >= m_output_count) { return hal::CONTROL_INVALID_ARGUMENT; }
    if (!m_bsp || m_prepared_input.expired()) {
        return hal::CONTROL_INVALID_STATE;
    }
    // realtime 口 1 对应 HWSCL2，最大 1080p；其余口最大 4K。
    capabilities = {16, (m_id == kRealtimeSclId && port == kRealtimeHwscl2Port) ? 1920u : 3840u,
                    16, (m_id == kRealtimeSclId && port == kRealtimeHwscl2Port) ? 1080u : 2160u, 2, 2, true, true};
    return hal::CONTROL_OK;
}

std::int32_t sigma_308_scl::get_output_config(
    std::uint32_t port, hal::scl_output_config& config) const
{
    hal::scl_output_capabilities capabilities;
    const auto status = get_output_capabilities(port, capabilities);
    if (status != 0) { return status; }
    const auto output = m_bsp->get_outport(port);
    const auto media = output ? output->get_mediainfo() : nullptr;
    if (!media || media->v.rc.w <= 0 || media->v.rc.h <= 0) { return hal::CONTROL_INVALID_STATE; }
    const auto crop = output->get_crop();
    hal::scl_output_config result;
    result.width = media->v.rc.w;
    result.height = media->v.rc.h;
    result.use_full_input = crop.w == 0 && crop.h == 0;
    result.crop = {crop.x, crop.y, crop.w, crop.h};
    config = result;
    return hal::CONTROL_OK;
}

std::int32_t sigma_308_scl::set_output_config(
    std::uint32_t port, const hal::scl_output_config& config)
{
    hal::scl_output_capabilities capabilities;
    auto status = get_output_capabilities(port, capabilities);
    if (status != 0) { return status; }
    const auto output = m_bsp->get_outport(port);
    if (!output || output->is_connected() || m_pulls.count(port)) { return hal::CONTROL_INVALID_STATE; }
    if (!config.width || !config.height) { return hal::CONTROL_INVALID_ARGUMENT; }
    if (config.width < capabilities.min_width || config.width > capabilities.max_width ||
        config.height < capabilities.min_height || config.height > capabilities.max_height ||
        config.width % 2 || config.height % 2) { return hal::CONTROL_UNSUPPORTED; }
    hal::media_info input;
    status = get_input_media_info(0, input);
    if (status != 0) { return status; }
    sv::SV_RECT crop{};
    if (!config.use_full_input) {
        const auto& requested = config.crop;
        if (!requested.width || !requested.height) { return hal::CONTROL_INVALID_ARGUMENT; }
        if (requested.width < 16 || requested.height < 16 ||
            requested.x % 2 || requested.y % 2 || requested.width % 2 || requested.height % 2 ||
            std::uint64_t(requested.x) + requested.width > input.width ||
            std::uint64_t(requested.y) + requested.height > input.height ||
            requested.x > 65535 || requested.y > 65535 ||
            requested.width > 65535 || requested.height > 65535) {
            return hal::CONTROL_UNSUPPORTED;
        }
        crop.x = requested.x; crop.y = requested.y;
        crop.w = requested.width; crop.h = requested.height;
    }
    // 未绑定时只保存端口配置；硬件组合校验由 sv_element 的绑定/使能执行。
    // 缩放/裁切配置不改变平台已有的缓冲对齐策略。
    return bsp_308g::configure_scl_output(m_bsp, port, config.width, config.height, crop,
                                         output->get_align_32())
        ? hal::CONTROL_OK : hal::CONTROL_INVALID_STATE;
}

sigma_308_scl::~sigma_308_scl()
{
    stop();
    // 正常路径中 pull 已由最后一个下游断开时释放。
    // 析构兜底仍先拆除隐含的 SCL -> pull 边，避免 BSP 留下失效 owner。
    for (const auto& item : m_pulls) { item.second->disconnect_inport(0); }
    m_pulls.clear();
    if (const auto upstream = m_prepared_input.lock()) {
        if (!release_input(0, upstream)) { SV_LOG_ERROR("adaptor.scl", "308G SCL: input cleanup failed during destruction"); }
    }
    m_bsp.reset();
    m_resource.reset();
}

std::int8_t sigma_308_scl::init()
{
    if (m_bsp) { return hal::CONTROL_OK; }
    if (!m_output_count) { return hal::CONTROL_UNSUPPORTED; }
    std::shared_ptr<bsp_308g::scl_instance> resource;
    bool occupied = false;
    const auto instance = m_id == kRealtimeSclId ?
        bsp_308g::scl_instance_id::realtime : bsp_308g::scl_instance_id::rdma;
    if (!bsp_308g::scl_instance::acquire(instance, resource, occupied)) {
        SV_LOG_ERROR("adaptor.scl", "308G SCL[%u]: resource acquisition failed, occupied=%d", m_id, occupied);
        return occupied ? hal::CONTROL_RESOURCE_BUSY : hal::CONTROL_CREATION_FAILED;
    }
    auto scl = resource->element();
    // get_instance 内部已 init/start，不再重复 init。
    // 出错时局部 shared_ptr 析构，BSP 回收已经启动的 channel。
    if (!scl->get_inport(0)) { return hal::CONTROL_INVALID_STATE; }
    // 仅准备平台端口属性，不设置业务宽高或裁切。
    // prepare_input 将为未配置输出准备上游默认尺寸；app 再按口配置后绑定下游。
    for (unsigned port = 0; port < m_output_count; ++port) {
        const auto output = scl->get_outport(port);
        if (!output || !output->set_subtype(sv::subtype_yuv420) || !output->set_depth(2, 4)) {
            return hal::CONTROL_INVALID_STATE;
        }
        // 有效尺寸不扩大到 32 对齐；硬件仍可能存在 stride/padding。
        output->set_align_32(false);
        if (m_id == kRealtimeSclId && port == kPreviewPresentationPort) {
            if (output->get_enable()) { return hal::CONTROL_INVALID_STATE; }
            // 通过sv_port_out公开接口转发到sv_scl，不能直接调用protected方法。
            // sv_scl在未使能时先保存方向标志，但返回false表示未立即写硬件。
            // 此处只预配置；后续enable_out_port会将缓存mirror/flip一起写入SDK，
            // 不为安装补偿提前使能输出，不修改录像/UVC所在的RDMA SCL口0。
            (void)output->set_mirror(true);
            (void)output->set_flip(true);
        }
    }
    m_resource = std::move(resource);
    m_bsp = std::move(scl);
    m_channel_started = true;
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_scl::deinit()
{
    if (m_running) { return hal::CONTROL_INVALID_STATE; }
    if (!m_bsp) { return hal::CONTROL_OK; }
    if (!m_pulls.empty()) { return hal::CONTROL_INVALID_STATE; }
    if (!m_prepared_input.expired() || m_bsp->get_inport(0)->is_connected()) { return hal::CONTROL_INVALID_STATE; }
    for (unsigned port = 0; port < m_output_count; ++port) {
        const auto output = m_bsp->get_outport(port);
        if (output && output->is_connected()) { return hal::CONTROL_INVALID_STATE; }
    }
    stop();
    m_bsp.reset();
    m_resource.reset();
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_scl::check_start() const
{
    if (!m_bsp) { return hal::CONTROL_INVALID_STATE; }
    const auto input = m_bsp->get_inport(0);
    if (!input || m_prepared_input.expired() || input->get_fps() <= 0) {
        return hal::CONTROL_INVALID_STATE;
    }
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_scl::start()
{
    return start_inner(nullptr);
}

std::int8_t sigma_308_scl::start_inner(sigma_308_element_control* control)
{
    if (m_running) { return hal::CONTROL_OK; }
    const auto status = check_start();
    if (status != 0) { return status; }
    if (!m_channel_started) {
        if (control) { control->start_one(m_bsp); }
        else { sigma_308_start_element(m_bsp); }
    }
    m_channel_started = true;
    // 先使本分支接收就绪，最后导通 ISP 输入；不重启公共 ISP。
    const auto pull_status = start_pulls();
    if (pull_status != 0) { stop(); return pull_status; }
    const auto bound = bind_input();
    if (bound != 0) { stop(); return bound; }
    m_running = true;
    return hal::CONTROL_OK;
}

std::int8_t sigma_308_scl::bind_input()
{
    const auto upstream = m_prepared_input.lock();
    const auto input = m_bsp ? m_bsp->get_inport(0) : nullptr;
    if (!upstream || !input) { return hal::CONTROL_INVALID_STATE; }
    if (input->is_connected()) {
        return input->m_connect_port.lock() == upstream ?
            hal::CONTROL_OK : hal::CONTROL_INVALID_STATE;
    }
    bsp_308g::input_endpoint target;
    if (!get_input_endpoint(0, target)) { return hal::CONTROL_INVALID_STATE; }
    if (!upstream->connect_next(input, target.bind_type)) {
        SV_LOG_ERROR("adaptor.scl", "308G SCL[%u]: failed to bind prepared ISP input", m_id);
        return hal::CONTROL_INVALID_STATE;
    }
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
    return start_inner(&control);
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
            SV_LOG_ERROR("adaptor.scl", "308G SCL: failed to start pull for output[%u]", item.first);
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

bool sigma_308_scl::prepare_input(
    std::uint32_t index, const std::shared_ptr<sv::sv_port_out>& upstream)
{
    if (index != 0 || !m_bsp || m_running || !m_prepared_input.expired() || !upstream) {
        return false;
    }
    const auto input = m_bsp->get_inport(index);
    const auto media = upstream->get_mediainfo();
    if (!input || input->is_connected() || !media || media->v.rc.w <= 0 ||
        media->v.rc.h <= 0 || upstream->get_fps() <= 0) { return false; }
    // 原 BSP 输入口在未连接时返回空规格。显式准备输出默认值，
    // 不伪造 m_connect_port，也不触发任何硬件绑定或端口使能。
    for (std::uint32_t port = 0; port < m_output_count; ++port) {
        const auto output = m_bsp->get_outport(port);
        if (!output || output->is_connected() || output->get_enable()) { return false; }
        const auto current = output->get_mediainfo();
        if ((!current || current->v.rc.w <= 0 || current->v.rc.h <= 0) &&
            !output->set_mediainfo(*media)) { return false; }
        output->set_fps(upstream->get_fps());
    }
    input->set_fps_from_up_element(upstream->get_fps());
    m_prepared_input = upstream;
    return true;
}

bool sigma_308_scl::release_input(
    std::uint32_t index, const std::shared_ptr<sv::sv_port_out>& upstream)
{
    if (index != 0 || !m_bsp || m_running || !upstream || m_prepared_input.lock() != upstream ||
        !m_pulls.empty()) { return false; }
    for (std::uint32_t port = 0; port < m_output_count; ++port) {
        const auto output = m_bsp->get_outport(port);
        if (output && output->is_connected()) { return false; }
    }
    const auto input = m_bsp->get_inport(index);
    if (!input) { return false; }
    if (input->is_connected()) {
        if (input->m_connect_port.lock() != upstream) { return false; }
        m_bsp->disconnect_inport(index);
        if (input->is_connected()) { return false; }
    }
    // connect_next 可能先使能上游再绑定失败；只清理没有其他消费者的口。
    // complete_disconnect 是原 sv_port_out 的公开收尾接口，会同步 m_enable。
    if (!upstream->is_connected() && upstream->get_enable()) {
        upstream->complete_disconnect(input);
        if (upstream->get_enable()) { return false; }
    }
    m_prepared_input.reset();
    input->set_fps_from_up_element(0);
    return true;
}

bool sigma_308_scl::get_input_endpoint(std::uint32_t index, bsp_308g::input_endpoint& endpoint) const
{
    if (index != 0 || !m_bsp || m_running) { return false; }
    // RDMA 从 ISP framebase 输出接入；不声明软件回调输入能力。
    const auto bind = m_id == kRealtimeSclId ?
        E_MI_SYS_BIND_TYPE_REALTIME : E_MI_SYS_BIND_TYPE_FRAME_BASE;
    endpoint = {m_bsp, index, true, false, bind};
    return true;
}

std::int32_t sigma_308_scl::get_input_media_info(std::uint32_t index, hal::media_info& info) const
{
    if (index != 0) { return hal::CONTROL_INVALID_ARGUMENT; }
    if (!m_bsp) { return hal::CONTROL_INVALID_STATE; }
    const auto upstream = m_prepared_input.lock();
    const auto media = upstream ? upstream->get_mediainfo() : nullptr;
    if (!media || media->v.rc.w <= 0 || media->v.rc.h <= 0 || upstream->get_fps() <= 0) {
        return hal::CONTROL_INVALID_STATE;
    }
    // prepare 阶段即能查询配置；此信息不表示输入已经实际导通。
    info = {static_cast<std::uint32_t>(media->v.rc.w),
            static_cast<std::uint32_t>(media->v.rc.h), hal::pixel_format::NV12,
            static_cast<std::uint32_t>(upstream->get_fps()), 1};
    return hal::CONTROL_OK;
}

std::int32_t sigma_308_scl::get_output_media_info(std::uint32_t index, hal::media_info& info) const
{
    if (index >= m_output_count) { return hal::CONTROL_INVALID_ARGUMENT; }
    if (!m_bsp) { return hal::CONTROL_INVALID_STATE; }
    const auto input = m_bsp->get_inport(0);
    if (!input || m_prepared_input.expired()) { return hal::CONTROL_INVALID_STATE; }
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
    if (!m_bsp) { return hal::CONTROL_INVALID_STATE; }
    if (out >= m_output_count) { return hal::CONTROL_INVALID_ARGUMENT; }
    if (m_prepared_input.expired()) { return hal::CONTROL_INVALID_STATE; }
    const auto* endpoint = dynamic_cast<const sigma_308_endpoint*>(&next);
    bsp_308g::input_endpoint target;
    if (!endpoint || !endpoint->get_input_endpoint(in, target)) {
        return hal::CONTROL_UNSUPPORTED;
    }
    if (!target.element) { return hal::CONTROL_INVALID_STATE; }
    const auto input = target.element->get_inport(target.port);
    if (!input || input->is_connected()) { return hal::CONTROL_INVALID_STATE; }
    const auto output = m_bsp->get_outport(out);
    if (!output) { return hal::CONTROL_INVALID_ARGUMENT; }
    // 运行中只增加空闲输出口上的硬件分支，不改已有软件 pull 的订阅和启停。
    if (m_running && (output->is_connected() || m_pulls.count(out))) {
        return hal::CONTROL_WOULD_BLOCK;
    }
    if (m_running && !target.hardware_binding) { return hal::CONTROL_UNSUPPORTED; }
    // 两种能力可同时存在；硬件绑定成功时无需取帧及像素拷贝。
    if (target.hardware_binding) {
        if (m_bsp->connect_next(target.element, out, target.port, target.bind_type)) {
            return hal::CONTROL_OK;
        }
        if (m_running || !target.software_callback || input->is_connected()) {
            return hal::CONTROL_INVALID_STATE;
        }
    }
    if (!target.software_callback) { return hal::CONTROL_UNSUPPORTED; }

    auto found = m_pulls.find(out);
    const bool created = found == m_pulls.end();
    if (created) {
        const auto name = std::string("hal308_scl_") + std::to_string(m_id) + "_chn_" +
                          std::to_string(m_bsp->get_chnid()) +
                          "_pull_" + std::to_string(out);
        hal::media_info media;
        const auto queried = get_output_media_info(out, media);
        if (queried != 0) { return static_cast<std::int8_t>(queried); }
        auto pull = std::make_shared<bsp_308g::nv12_pull>(name, media.width, media.height);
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
    if (!m_bsp) { return hal::CONTROL_INVALID_STATE; }
    if (out >= m_output_count) { return hal::CONTROL_INVALID_ARGUMENT; }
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
    // 软件回调及 pull 的动态停止/拆订阅尚未实现，运行时拒绝且不修改连接。
    if (m_running) { return hal::CONTROL_UNSUPPORTED; }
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

#include "bitstream_file.h"

namespace bsp_308g {

bitstream_file::bitstream_file(const std::string& name)
    : sv_element_customize(name, kInputCount, kOutputCount) {}

bitstream_file::~bitstream_file()
{
    if (!stop()) { stop(); }
}

bool bitstream_file::set_path(const std::string& path)
{
    return m_file.set_path(path);
}

bool bitstream_file::can_connected(std::shared_ptr<sv::sv_port_out> upstream,
                                   std::shared_ptr<sv::sv_port_in> input)
{
    if (!upstream || !input) { return false; }
    const auto codec = upstream->get_subtype();
    return codec == sv::subtype_h264 || codec == sv::subtype_h265 || codec == sv::subtype_jpeg;
}

bool bitstream_file::start()
{
    if (m_started) { return true; }
    const auto input = get_inport(kInputPort);
    if (!input || !input->is_connected() || !m_file.start()) { return false; }
    if (!sv::sv_element::start()) {
        m_file.stop();
        return false;
    }
    return true;
}

bool bitstream_file::stop()
{
    // 控制方先停止 VENC；其停止返回后不再进入本回调，再关闭本节点入口。
    if (m_started && !sv::sv_element::stop()) { return false; }
    return m_file.stop();
}

void bitstream_file::data_cb_custom(int port, mem_pool::buf_ptr buffer)
{
    if (port != kInputPort || !buffer || buffer->get_len() <= 0) { return; }
    // 同步使用数据；返回前写完，不保存裸指针或申请第二份编码缓冲。
    // 失败由写入器记录并关闭接收，stop 再向 HAL 反馈。
    m_file.append(buffer->get_data(), static_cast<std::size_t>(buffer->get_len()));
    return;
}

}

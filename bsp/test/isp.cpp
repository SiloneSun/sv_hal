#include "isp.h"
#include "utils/log.h"

namespace test_bsp {

int isp::get_output_media_info(std::uint32_t port_index, media_info& info) const
{
    if (port_index!=0) { return -2; }
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_initialized) { return -4; }
    }
    // 不持有本节点锁向上游查询，避免与向下游转发的加锁顺序相反。
    return get_input_media_info(0,info);
}

int isp::init()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_initialized=true;
    return 0;
}

int isp::deinit()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_running) { return -4; }
    m_initialized=false;
    return 0;
}

int isp::start()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_initialized) { return -4; }
    m_running=true;
    return 0;
}

int isp::stop()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_running=false;
    return 0;
}

bool isp::data_callback(const frame& value)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_running || !value.buffer) { return false; }
    // 传递原帧及其共享缓冲引用，不复制像素；不在 ISP 中保留该帧。
    // LOGD("ISP: %p\n", static_cast<const void*>(value.buffer.get()));
    dispatch_frame(value);
    return true;
}

}

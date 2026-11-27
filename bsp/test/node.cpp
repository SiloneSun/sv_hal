#include "node.h"
#include <algorithm>
namespace test_bsp {
int node::get_input_media_info(std::uint32_t port_index, media_info& info) const
{
    if (!m_input || port_index!=0) { return -2; }
    std::shared_ptr<node> previous;
    {
        std::lock_guard<std::mutex> lock(m_links_mutex);
        previous=m_previous.lock();
    }
    if (!previous) { return -4; }
    media_info result;
    auto status=previous->get_output_media_info(0,result);
    if (status==0) { info=result; }
    return status;
}
int node::get_output_media_info(std::uint32_t port_index, media_info&) const
{
    return !m_output || port_index!=0 ? -2 : -1;
}
int node::connect_next(const std::shared_ptr<node>& next)
{
    if (!m_output || !next || !next->m_input || next.get()==this) { return -2; }
    auto self=weak_from_this().lock();
    if (!self) { return -4; }
    // 单输入节点只允许一个上游；拒绝环，避免格式查询及帧分发递归。
    for (auto upstream=self;upstream;) {
        if (upstream==next) { return -2; }
        std::shared_ptr<node> previous;
        {
            std::lock_guard<std::mutex> lock(upstream->m_links_mutex);
            previous=upstream->m_previous.lock();
        }
        upstream=std::move(previous);
    }
    std::scoped_lock lock(m_links_mutex,next->m_links_mutex);
    for (auto& link:m_next) { if (link.lock()==next) { return -2; } }
    if (!next->m_previous.expired()) { return -2; }
    m_next.push_back(next);
    next->m_previous=self;
    return 0;
}
int node::disconnect_next(const std::shared_ptr<node>& next)
{
    if (!next || next.get()==this) { return -2; }
    std::scoped_lock lock(m_links_mutex,next->m_links_mutex);
    auto it=std::find_if(m_next.begin(),m_next.end(),[&](const auto& link){return link.lock()==next;});
    if (it==m_next.end()) { return -2; }
    m_next.erase(it);
    next->m_previous.reset();
    return 0;
}
void node::dispatch_frame(const frame& value)
{
    std::vector<std::shared_ptr<node>> receivers;
    {
        std::lock_guard<std::mutex> lock(m_links_mutex);
        for (auto& link:m_next) { if (auto next=link.lock()) { receivers.push_back(next); } }
    }
    for (auto& next:receivers) { next->data_callback(value); }
    return;
}
}

#include "hal_pipeline.h"
#include <algorithm>
#include <utility>
namespace hal {
pipeline::pipeline(std::unique_ptr<pipeline_backend> backend)
    : m_backend(std::move(backend)) {}

std::int8_t pipeline::start_node(node& value)
{
    external_call unlocked(*this);
    return m_backend ? m_backend->start_node(value) : value.start();
}

std::int8_t pipeline::stop_node(node& value)
{
    external_call unlocked(*this);
    return m_backend ? m_backend->stop_node(value) : value.stop();
}

pipeline::~pipeline()
{
    retry_reconfiguration(); // 恢复失败时仍保持析构的尽力清理语义。
    // 析构时先停止所有功能，再释放资源，尽量避免底层清理时仍有数据回调。
    for (const auto& feature : m_features) {
        if (stop_feature(feature.first) != 0) { break; }
    }
    while (!m_features.empty()) {
        if (release_feature(m_features.begin()->first) != 0) { break; }
    }
    // 正常路径应显式 clear_nodes，以便处理错误；析构只能尽力回收。
    clear_nodes();
    deinit();
    // 清理失败的残留对象也须在锁仍有效时销毁，且不持状态锁调用析构。
    control_lock lock(*this);
    for (auto& item : m_nodes) { item.second->m_pipeline = nullptr; }
    for (auto& item : m_features) {
        if (item.second.pending_node) { item.second.pending_node->m_pipeline = nullptr; }
    }
    decltype(m_nodes) retired_nodes;
    decltype(m_features) retired_features;
    retired_nodes.swap(m_nodes);
    retired_features.swap(m_features);
    m_edges.clear();
    m_node_users.clear();
    m_node_runners.clear();
    m_cleanup_order.clear();
    {
        external_call unlocked(*this);
        m_reconfiguration.reset();
        retired_features.clear();
        retired_nodes.clear();
        m_backend.reset();
    }
}

std::int8_t pipeline::add_node(std::string name, std::shared_ptr<node> value)
{
    control_lock lock(*this);
    if (!lock.owns_lock()) { return CONTROL_WOULD_BLOCK; }
    if (!m_features.empty()) { return CONTROL_INVALID_STATE; }
    // 保留外层引用，拒绝登记时也在控制锁释放后才析构入参。
    return add_node_inner(std::move(name), value);
}
std::int8_t pipeline::add_node_inner(std::string name, std::shared_ptr<node> value, bool reserved)
{
    if (m_running || !m_cleanup_order.empty() || !value || name.empty() || m_nodes.count(name)) {
        return CONTROL_INVALID_ARGUMENT;
    }
    if (reserved) {
        if (value->m_pipeline.load() != this) { return CONTROL_INVALID_ARGUMENT; }
    } else {
        pipeline* expected = nullptr;
        if (!value->m_pipeline.compare_exchange_strong(expected, this)) { return CONTROL_INVALID_ARGUMENT; }
    }
    try { m_nodes.emplace(std::move(name),value); }
    catch (...) { if (!reserved) { value->m_pipeline = nullptr; } throw; }
    return 0;
}
std::int8_t pipeline::remove_node(std::string name)
{
    control_lock lock(*this);
    if (!lock.owns_lock()) { return CONTROL_WOULD_BLOCK; }
    if (!m_features.empty()) { return CONTROL_INVALID_STATE; }
    auto it=m_nodes.find(name);
    if (m_initialized || !m_cleanup_order.empty() || it==m_nodes.end()) { return CONTROL_INVALID_STATE; }
    auto retired = std::move(it->second);
    retired->m_pipeline=nullptr;
    m_nodes.erase(it);
    { external_call unlocked(*this); retired.reset(); }
    return 0;
}
std::shared_ptr<node> pipeline::get_node(std::string name)
{
    std::lock_guard<std::mutex> lock(m_state_mutex);
    auto it=m_nodes.find(name);
    return it==m_nodes.end() ? nullptr : it->second;
}
std::vector<node*> pipeline::order() const
{
    std::map<node*,unsigned> indegree;
    for (const auto& item:m_nodes) { indegree[item.second.get()]=0; }
    for (const auto& e:m_edges) { ++indegree[e.in->owner()]; }
    std::vector<node*> ready,result;
    for (const auto& item:indegree) { if (!item.second) { ready.push_back(item.first); } }
    while (!ready.empty()) {
        auto* current=ready.back(); ready.pop_back(); result.push_back(current);
        for (const auto& e:m_edges) {
            if (e.out->owner()==current && --indegree[e.in->owner()]==0) {
                ready.push_back(e.in->owner());
            }
        }
    }
    return result;
}
std::int8_t pipeline::init()
{
    control_lock lock(*this);
    if (!lock.owns_lock()) { return CONTROL_WOULD_BLOCK; }
    if (m_reconfiguration) { return CONTROL_INVALID_STATE; }
    if (!m_preparing_feature.empty() || m_releasing_resources || m_controlling_features) {
        return CONTROL_INVALID_STATE;
    }
    // 当前无额外系统资源；只管理 pipeline 自身的可用状态。
    m_initialized=true;
    return 0;
}
bool pipeline::is_initialized() const
{
    std::lock_guard<std::mutex> lock(m_state_mutex);
    return m_initialized;
}
std::int8_t pipeline::deinit()
{
    control_lock lock(*this);
    if (!lock.owns_lock()) { return CONTROL_WOULD_BLOCK; }
    if (m_running || !m_edges.empty() || !m_features.empty()) { return CONTROL_INVALID_STATE; }
    m_initialized=false;
    return 0;
}
std::int8_t pipeline::disconnect_all()
{
    if (m_running) { return CONTROL_INVALID_STATE; }
    // 按下游到上游的拓扑顺序拆除输入边，不依赖 connect 的添加顺序。
    const auto& nodes=m_cleanup_order;
    for (auto it=nodes.rbegin();it!=nodes.rend();++it) {
        for (std::size_t i=0;i<m_edges.size();) {
            auto edge=m_edges[i];
            if (edge.in->owner()!=*it) { ++i; continue; }
            auto status=disconnect_inner(edge.out,edge.in);
            if (status!=0) { return status; }
        }
    }
    return 0;
}
std::int8_t pipeline::clear_nodes()
{
    control_lock lock(*this);
    if (!lock.owns_lock()) { return CONTROL_WOULD_BLOCK; }
    if (!m_features.empty()) { return CONTROL_INVALID_STATE; }
    // 拆链会改变拓扑；保存到成员中，失败重试仍沿用原顺序。
    if (m_cleanup_order.empty()) { m_cleanup_order=order(); }
    auto status=stop_inner();
    if (status!=0) { return status; }
    status=disconnect_all();
    if (status!=0) { return status; }
    while (!m_cleanup_order.empty()) {
        auto* value=m_cleanup_order.back();
        { external_call unlocked(*this); status=value->deinit(); }
        if (status!=0) { return status; }
        // 只删除已成功回收的节点，失败重试不会重复 deinit 它们。
        value->m_pipeline=nullptr;
        std::shared_ptr<node> retired;
        for (auto entry=m_nodes.begin();entry!=m_nodes.end();++entry) {
            if (entry->second.get()==value) {
                retired = std::move(entry->second); m_nodes.erase(entry); break;
            }
        }
        m_cleanup_order.pop_back();
        { external_call unlocked(*this); retired.reset(); }
    }
    return 0;
}
std::int8_t pipeline::connect(hal_node_port_out* out, hal_node_port_in* in)
{
    control_lock lock(*this);
    if (!lock.owns_lock()) { return CONTROL_WOULD_BLOCK; }
    if (!m_features.empty()) { return CONTROL_INVALID_STATE; }
    return connect_inner(out, in);
}
std::int8_t pipeline::connect_inner(hal_node_port_out* out, hal_node_port_in* in,
                                   const std::string& feature)
{
    if (!m_initialized || m_running || !m_cleanup_order.empty()) { return CONTROL_INVALID_STATE; }
    if (!out || !in || !out->owner() || !in->owner() ||
        out->owner()->get_outport(out->index())!=out ||
        in->owner()->get_inport(in->index())!=in ||
        out->owner()->m_pipeline!=this || in->owner()->m_pipeline!=this ||
        out->owner()==in->owner()) { return CONTROL_INVALID_ARGUMENT; }
    for (const auto& e:m_edges) {
        if (e.in==in) { return CONTROL_INVALID_ARGUMENT; }
    }
    // 先验证拓扑，再执行底层绑定；失败不留下逻辑连接。
    edge connection{out, in, {}};
    if (!feature.empty()) { connection.users.insert(feature); }
    m_edges.push_back(std::move(connection));
    try {
        if (order().size()!=m_nodes.size()) { m_edges.pop_back(); return CONTROL_INVALID_ARGUMENT; }
    } catch (...) {
        // 尚未触及底层绑定，撤回临时拓扑即可。
        m_edges.pop_back();
        throw;
    }
    // 功能归属在调用 BSP 前已登记；若 BSP 抛异常，保留边供 prepare 回退断开。
    std::int8_t status;
    { external_call unlocked(*this);
      status=out->owner()->connect_next(*in->owner(),out->index(),in->index()); }
    if (status!=0) { m_edges.pop_back(); }
    return status;
}
std::int8_t pipeline::disconnect(hal_node_port_out* out, hal_node_port_in* in)
{
    control_lock lock(*this);
    if (!lock.owns_lock()) { return CONTROL_WOULD_BLOCK; }
    if (!m_features.empty()) { return CONTROL_INVALID_STATE; }
    return disconnect_inner(out, in);
}
std::int8_t pipeline::disconnect_inner(hal_node_port_out* out, hal_node_port_in* in)
{
    if (m_running) { return CONTROL_INVALID_STATE; }
    auto it=std::find_if(m_edges.begin(),m_edges.end(),[&](const edge& e){return e.out==out && e.in==in;});
    if (it==m_edges.end()) { return CONTROL_INVALID_ARGUMENT; }
    std::int8_t status;
    if (!it->binding_active) { m_edges.erase(it); return CONTROL_OK; }
    { external_call unlocked(*this);
      status=out->owner()->disconnect_next(*in->owner(),out->index(),in->index()); }
    if (!status) { m_edges.erase(it); }
    return status;
}
std::int8_t pipeline::start()
{
    control_lock lock(*this);
    if (!lock.owns_lock()) { return CONTROL_WOULD_BLOCK; }
    if (!m_features.empty()) { return CONTROL_INVALID_STATE; }
    if (!m_cleanup_order.empty()) { return CONTROL_INVALID_STATE; }
    if (m_running) { return 0; }
    if (!m_initialized) { return CONTROL_INVALID_STATE; }
    auto nodes=order();
    std::vector<node*> started;
    // 先准备下游，再启动上游生产者；共享节点只执行一次。
    for (auto it=nodes.rbegin();it!=nodes.rend();++it) {
        auto status=start_node(**it);
        if (status!=0) {
            // 若回滚停止失败，保留运行状态，让 clear_nodes 可以再次停止。
            for (auto rollback=started.rbegin();rollback!=started.rend();++rollback) {
                if (stop_node(**rollback)!=0) { m_running=true; break; }
            }
            return status;
        }
        started.push_back(*it);
    }
    m_running=true;
    return 0;
}
std::int8_t pipeline::stop()
{
    control_lock lock(*this);
    if (!lock.owns_lock()) { return CONTROL_WOULD_BLOCK; }
    return stop_inner();
}
std::int8_t pipeline::stop_inner()
{
    if (!m_features.empty()) { return CONTROL_INVALID_STATE; }
    // 上游先退出并 join；下游随后排空队列。
    const auto nodes=m_cleanup_order.empty() ? order() : m_cleanup_order;
    for (auto* value:nodes) {
        auto status=stop_node(*value);
        if (status!=0) { m_running=true; return status; }
    }
    m_running=false;
    return 0;
}
std::int8_t pipeline::pause()
{
    control_lock lock(*this);
    return lock.owns_lock() ? CONTROL_UNSUPPORTED : CONTROL_WOULD_BLOCK;
}
std::int8_t pipeline::resume()
{
    control_lock lock(*this);
    return lock.owns_lock() ? CONTROL_UNSUPPORTED : CONTROL_WOULD_BLOCK;
}
}

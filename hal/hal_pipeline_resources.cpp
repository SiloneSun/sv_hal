#include "hal_pipeline.h"
#include <algorithm>
#include <utility>

namespace hal {

std::int8_t pipeline::resource_request::configure(
    const std::function<std::int8_t()>& apply, const std::function<std::int8_t()>& restore)
{
    return configure({}, apply, restore);
}

std::int8_t pipeline::resource_request::configure(std::string key,
    const std::function<std::int8_t()>& apply, const std::function<std::int8_t()>& restore)
{
    std::lock_guard<std::mutex> lock(m_owner.m_state_mutex);
    if (m_owner.m_preparing_thread != std::this_thread::get_id()) { return CONTROL_INVALID_STATE; }
    if (m_in_request) { m_status = CONTROL_INVALID_STATE; return m_status; }
    if (m_status != CONTROL_OK) { return m_status; }
    if (!apply || !restore) { m_status = CONTROL_INVALID_ARGUMENT; return m_status; }
    if (!key.empty()) {
        for (const auto& action : m_owner.m_features.at(m_feature).actions) {
            if (action.configuration_key == key) { m_status = CONTROL_INVALID_ARGUMENT; return m_status; }
        }
    }
    m_in_request = true;
    try {
        m_owner.m_features.at(m_feature).actions.push_back({{}, nullptr, nullptr, restore, std::move(key)});
        std::int8_t status;
        { external_call unlocked(m_owner); status = apply(); }
        if (m_status == CONTROL_OK) { m_status = status; }
    } catch (...) {
        m_in_request = false;
        m_status = CONTROL_INVALID_STATE;
        throw;
    }
    m_in_request = false;
    return m_status;
}

std::int8_t pipeline::resource_request::acquire_node(const std::string& name,
                                                   const node_creator& create)
{
    // 旧的自定义软件节点接口仍可用；空回调也交由统一入口记录失败。
    node_result_creator adapted;
    if (create) {
        adapted = [create] {
            auto value = create();
            return node_creation_result{value ? CONTROL_OK : CONTROL_UNSUPPORTED, value};
        };
    }
    return acquire_named_node(name, adapted);
}

std::int8_t pipeline::resource_request::acquire_node(
    HW_TYPE type, node_id id, const node_result_creator& create)
{
    return acquire_named_node(make_node_name(type, id), create);
}

std::int8_t pipeline::resource_request::connect(
    HW_TYPE upstream, node_id upstream_id, std::uint32_t output,
    HW_TYPE downstream, node_id downstream_id, std::uint32_t input)
{
    return connect(make_node_name(upstream, upstream_id), output,
                   make_node_name(downstream, downstream_id), input);
}

std::int8_t pipeline::resource_request::acquire_named_node(const std::string& name,
                                                         const node_result_creator& create)
{
    std::lock_guard<std::mutex> lock(m_owner.m_state_mutex);
    if (m_owner.m_preparing_thread != std::this_thread::get_id()) { return CONTROL_INVALID_STATE; }
    if (m_in_request) { m_status = CONTROL_INVALID_STATE; return m_status; }
    if (m_status == CONTROL_OK) {
        m_in_request = true;
        try {
            auto status = m_owner.acquire_feature_node(m_feature, name, create);
            if (m_status == CONTROL_OK) { m_status = status; }
        }
        catch (...) { m_in_request = false; m_status = CONTROL_INVALID_STATE; throw; }
        m_in_request = false;
    }
    return m_status;
}

std::int8_t pipeline::resource_request::connect(const std::string& upstream, std::uint32_t output,
                                              const std::string& downstream, std::uint32_t input)
{
    std::lock_guard<std::mutex> lock(m_owner.m_state_mutex);
    if (m_owner.m_preparing_thread != std::this_thread::get_id()) { return CONTROL_INVALID_STATE; }
    if (m_in_request) { m_status = CONTROL_INVALID_STATE; return m_status; }
    if (m_status == CONTROL_OK) {
        m_in_request = true;
        try {
            auto status = m_owner.acquire_feature_connection(m_feature, upstream, output, downstream, input);
            if (m_status == CONTROL_OK) { m_status = status; }
        }
        catch (...) { m_in_request = false; m_status = CONTROL_INVALID_STATE; throw; }
        m_in_request = false;
    }
    return m_status;
}

std::int8_t pipeline::prepare_feature(
    std::string feature, const std::function<std::int8_t(resource_request&)>& prepare)
{
    control_lock lock(*this);
    if (!lock.owns_lock()) { return CONTROL_WOULD_BLOCK; }
    return prepare_feature_inner(std::move(feature), prepare);
}

std::int8_t pipeline::prepare_feature_inner(
    std::string feature, const std::function<std::int8_t(resource_request&)>& prepare)
{
    if (m_reconfiguration) { return CONTROL_INVALID_STATE; }
    if (feature.empty() || !prepare) { return CONTROL_INVALID_ARGUMENT; }
    if (!m_initialized || m_running || !m_cleanup_order.empty() || !m_preparing_feature.empty() ||
        m_releasing_resources || m_controlling_features ||
        m_node_users.size() != m_nodes.size()) { return CONTROL_INVALID_STATE; }
    // 任一未完成清理都阻止继续准备，避免复用处在不确定状态的资源。
    for (const auto& entry : m_features) {
        if (!entry.second.prepared || entry.second.runtime_failed) { return CONTROL_INVALID_STATE; }
    }
    if (m_features.count(feature)) { return CONTROL_OK; }

    resource_request request(*this, feature);
    m_features.emplace(feature, feature_resources{});
    std::int8_t status = CONTROL_OK;
    try {
        m_preparing_feature = feature;
        m_preparing_thread = std::this_thread::get_id();
        { external_call unlocked(*this); status = prepare(request); }
    } catch (...) {
        m_preparing_feature.clear();
        m_preparing_thread = {};
        release_feature_inner(feature);
        throw;
    }
    m_preparing_feature.clear();
    m_preparing_thread = {};
    if (request.m_status != CONTROL_OK) { status = request.m_status; }
    if (status != CONTROL_OK) {
        // 返回准备原始错误；回退错误单独保存在 feature_cleanup_status 中。
        release_feature_inner(feature);
        return status;
    }
    m_features.at(feature).prepared = true;
    return CONTROL_OK;
}

std::int8_t pipeline::acquire_feature_node(const std::string& feature, const std::string& name,
                                          const node_result_creator& create)
{
    if (m_preparing_feature != feature || m_releasing_resources) { return CONTROL_INVALID_STATE; }
    if (name.empty() || !create) { return CONTROL_INVALID_ARGUMENT; }
    auto& resources = m_features.at(feature);
    auto found = m_nodes.find(name);
    if (found != m_nodes.end()) {
        auto& users = m_node_users.at(name);
        if (users.count(feature)) { return CONTROL_OK; }
        resources.actions.push_back({name, nullptr, nullptr});
        try { users.insert(feature); }
        catch (...) { resources.actions.pop_back(); throw; }
        return CONTROL_OK;
    }

    node_creation_result created;
    { external_call unlocked(*this); created = create(); }
    if (created.status != CONTROL_OK) {
        // 在外部调用区域释放错误结果携带的对象，避免析构重入状态锁。
        const auto status = created.status;
        { external_call unlocked(*this); created.value.reset(); }
        return static_cast<std::int8_t>(status);
    }
    auto value = std::move(created.value);
    if (!value) { return CONTROL_CREATION_FAILED; }
    // 创建回调必须返回未登记、未初始化的实例，不得接管其他 pipeline 的节点。
    pipeline* expected = nullptr;
    if (!value->m_pipeline.compare_exchange_strong(expected, this)) {
        external_call unlocked(*this);
        value.reset();
        return CONTROL_INVALID_ARGUMENT;
    }
    resources.pending_node = value;
    std::int8_t status;
    { external_call unlocked(*this); status = value->init(); }
    if (status != CONTROL_OK) { return status; }
    // 在登记前记录申请；add_node_inner 不成功时由 pending_node 回收对象。
    resources.actions.push_back({name, nullptr, nullptr});
    try {
        m_node_users.emplace(name, std::set<std::string>{feature});
        status = add_node_inner(name, value, true);
    } catch (...) {
        m_node_users.erase(name);
        resources.actions.pop_back();
        throw;
    }
    if (status != CONTROL_OK) {
        m_node_users.erase(name);
        resources.actions.pop_back();
        return status;
    }
    resources.pending_node.reset();
    return CONTROL_OK;
}

std::int8_t pipeline::acquire_feature_connection(const std::string& feature,
                                                const std::string& upstream, std::uint32_t output,
                                                const std::string& downstream, std::uint32_t input)
{
    if (m_preparing_feature != feature || m_releasing_resources) { return CONTROL_INVALID_STATE; }
    auto source = m_nodes.find(upstream), destination = m_nodes.find(downstream);
    if (source == m_nodes.end() || destination == m_nodes.end() ||
        !m_node_users.at(upstream).count(feature) || !m_node_users.at(downstream).count(feature)) {
        return CONTROL_INVALID_ARGUMENT;
    }
    auto* out = source->second->get_outport(output);
    auto* in = destination->second->get_inport(input);
    if (!out || !in) { return CONTROL_INVALID_ARGUMENT; }
    auto& actions = m_features.at(feature).actions;
    // 检索是否已有此edge
    auto existing = std::find_if(m_edges.begin(), m_edges.end(), [&](const edge& value) {
        return value.out == out && value.in == in;
    });

    if (existing != m_edges.end()) {
        // 存在edge， 是否是同一个feature登记的？
        if (existing->users.count(feature)) { return CONTROL_OK; } // 是同一个feature已经登记过这条edge，直接返回
        actions.push_back({{}, out, in});
        try { existing->users.insert(feature); } // 将这个feature加入到这条edge的users中，即 登记该feature的连接申请
        catch (...) { actions.pop_back(); throw; }
        return CONTROL_OK;
    }
    // 先预留撤回记录；失败时底层 connect 的既有约定是不保留该连接。
    actions.push_back({{}, out, in});
    std::int8_t status = CONTROL_OK;
    try { status = connect_inner(out, in, feature); }
    catch (...) {
        // 分配/拓扑检查失败尚未留下边；BSP 调用抛异常则已登记归属，留待断开。
        const bool recorded = std::any_of(m_edges.begin(), m_edges.end(), [&](const edge& e) {
            return e.out == out && e.in == in && e.users.count(feature);
        });
        if (!recorded) { actions.pop_back(); }
        throw;
    }
    if (status != CONTROL_OK) { actions.pop_back(); return status; }
    return CONTROL_OK;
}

std::int8_t pipeline::release_feature(std::string feature)
{
    control_lock lock(*this);
    if (!lock.owns_lock()) { return CONTROL_WOULD_BLOCK; }
    if (m_reconfiguration) { return CONTROL_INVALID_STATE; }
    if (feature.empty()) { return CONTROL_INVALID_ARGUMENT; }
    if (m_running || !m_preparing_feature.empty() || !m_cleanup_order.empty() || m_releasing_resources ||
        m_controlling_features) {
        return CONTROL_INVALID_STATE;
    }
    m_controlling_features = true;
    auto status = stop_feature_inner(feature);
    m_controlling_features = false;
    if (status != CONTROL_OK) { return status; }
    return release_feature_inner(feature);
}

std::int8_t pipeline::release_feature_inner(const std::string& feature)
{
    if (m_releasing_resources) { return CONTROL_INVALID_STATE; }
    auto entry = m_features.find(feature);
    if (entry == m_features.end()) { return CONTROL_OK; }
    // 只要求本功能已停止；其他功能的运行申请由逐节点/逐连接计数保护。
    if (!entry->second.running_nodes.empty()) { return CONTROL_INVALID_STATE; }
    // deinit/disconnect 可能执行外部回调；在整个清理期间阻止重入修改资源表。
    struct release_guard {
        bool& active;
        ~release_guard() { active = false; }
    } guard{m_releasing_resources};
    m_releasing_resources = true;
    auto& resources = entry->second;
    resources.prepared = false;
    resources.cleanup_status = CONTROL_OK;
    if (resources.pending_node) {
        try {
            std::int8_t status;
            { external_call unlocked(*this); status = resources.pending_node->deinit(); }
            resources.cleanup_status = status;
        }
        catch (...) { resources.cleanup_status = CONTROL_INVALID_STATE; }
        if (resources.cleanup_status != CONTROL_OK) { return resources.cleanup_status; }
        resources.pending_node->m_pipeline = nullptr;
        auto retired = std::move(resources.pending_node);
        { external_call unlocked(*this); retired.reset(); }
    }

    // 反向撤回成功操作。申请端点总在连接之前，所以相关边先于最后节点申请释放。
    while (!resources.actions.empty()) {
        const auto& action = resources.actions.back();
        if (action.restore) {
            try {
                external_call unlocked(*this);
                resources.cleanup_status = action.restore();
            } catch (...) { resources.cleanup_status = CONTROL_INVALID_STATE; }
            if (resources.cleanup_status != CONTROL_OK) { return resources.cleanup_status; }
        } else if (!action.name.empty()) {
            auto users = m_node_users.find(action.name);
            auto value = m_nodes.find(action.name);
            if (users == m_node_users.end() || value == m_nodes.end() || !users->second.count(feature)) {
                resources.cleanup_status = CONTROL_INVALID_STATE;
                return resources.cleanup_status;
            }
            if (users->second.size() == 1) {
                const auto* owner = value->second.get();
                if (m_node_runners.count(value->second.get())) {
                    resources.cleanup_status = CONTROL_WOULD_BLOCK;
                    return resources.cleanup_status;
                }
                const bool connected = std::any_of(m_edges.begin(), m_edges.end(), [&](const edge& e) {
                    return e.out->owner() == owner || e.in->owner() == owner;
                });
                if (connected) { resources.cleanup_status = CONTROL_INVALID_STATE; }
                else {
                    try {
                        std::int8_t status;
                        { external_call unlocked(*this); status = value->second->deinit(); }
                        resources.cleanup_status = status;
                    }
                    catch (...) { resources.cleanup_status = CONTROL_INVALID_STATE; }
                }
                if (resources.cleanup_status != CONTROL_OK) { return resources.cleanup_status; }
                auto retired = std::move(value->second);
                retired->m_pipeline = nullptr;
                m_nodes.erase(value);
                m_node_users.erase(users);
                { external_call unlocked(*this); retired.reset(); }
            } else {
                users->second.erase(feature);
            }
        } else {
            auto connection = std::find_if(m_edges.begin(), m_edges.end(), [&](const edge& e) {
                return e.out == action.out && e.in == action.in;
            });
            if (connection == m_edges.end() || !connection->users.count(feature)) {
                resources.cleanup_status = CONTROL_INVALID_STATE;
                return resources.cleanup_status;
            }
            if (connection->users.size() == 1) {
                try { resources.cleanup_status = disconnect_inner(action.out, action.in); }
                catch (...) { resources.cleanup_status = CONTROL_INVALID_STATE; }
                if (resources.cleanup_status != CONTROL_OK) { return resources.cleanup_status; }
            } else {
                connection->users.erase(feature);
            }
        }
        // 失败不丢记录，不提前扣最后一个申请，重试不会重复撤回已成功步骤。
        resources.actions.pop_back();
    }
    m_features.erase(entry);
    return CONTROL_OK;
}

pipeline::feature_status pipeline::get_feature_status(const std::string& feature) const
{
    std::lock_guard<std::mutex> lock(m_state_mutex);
    const auto found = m_features.find(feature);
    if (found == m_features.end()) { return {}; }
    const auto& value = found->second;
    return {true, value.prepared, value.running, value.runtime_failed,
            !value.running_nodes.empty(), value.cleanup_status};
}

std::int8_t pipeline::feature_cleanup_status(const std::string& feature) const
{
    std::lock_guard<std::mutex> lock(m_state_mutex);
    const auto found = m_features.find(feature);
    return found == m_features.end() ? CONTROL_OK : found->second.cleanup_status;
}

std::size_t pipeline::node_reference_count(const std::string& name) const
{
    std::lock_guard<std::mutex> lock(m_state_mutex);
    const auto found = m_node_users.find(name);
    return found == m_node_users.end() ? 0 : found->second.size();
}

std::size_t pipeline::connection_reference_count(const std::string& upstream, std::uint32_t output,
                                                const std::string& downstream, std::uint32_t input) const
{
    std::lock_guard<std::mutex> lock(m_state_mutex);
    const auto source = m_nodes.find(upstream), destination = m_nodes.find(downstream);
    if (source == m_nodes.end() || destination == m_nodes.end()) { return 0; }
    const auto* out = source->second->get_outport(output);
    const auto* in = destination->second->get_inport(input);
    for (const auto& connection : m_edges) {
        if (connection.out == out && connection.in == in) { return connection.users.size(); }
    }
    return 0;
}

std::size_t pipeline::node_running_count(const std::string& name) const
{
    std::lock_guard<std::mutex> lock(m_state_mutex);
    const auto value = m_nodes.find(name);
    if (value == m_nodes.end()) { return 0; }
    const auto users = m_node_runners.find(value->second.get());
    return users == m_node_runners.end() ? 0 : users->second.size();
}

std::int8_t pipeline::start_feature(std::string feature)
{
    control_lock lock(*this);
    if (!lock.owns_lock()) { return CONTROL_WOULD_BLOCK; }
    if (m_reconfiguration) { return CONTROL_INVALID_STATE; }
    if (!m_initialized || m_running || !m_cleanup_order.empty() || !m_preparing_feature.empty() ||
        m_releasing_resources || m_controlling_features) { return CONTROL_INVALID_STATE; }
    auto entry = m_features.find(feature);
    if (entry == m_features.end() || !entry->second.prepared) { return CONTROL_INVALID_STATE; }
    for (const auto& item : m_features) {
        if (!item.second.prepared || item.second.runtime_failed) { return CONTROL_INVALID_STATE; }
    }
    auto& resources = entry->second;
    if (resources.running) { return CONTROL_OK; }
    // 按全图拓扑筛选本功能节点，不依赖业务申请节点的先后次序。
    const auto nodes = order();
    resources.running_nodes.reserve(nodes.size());
    struct control_guard {
        bool& active;
        ~control_guard() { active = false; }
    } guard{m_controlling_features};
    m_controlling_features = true;
    std::int8_t status = CONTROL_OK;
    try {
        for (auto it = nodes.rbegin(); it != nodes.rend(); ++it) {
            auto* value = *it;
            const auto requested = std::any_of(resources.actions.begin(), resources.actions.end(),
                [&](const resource_action& action) {
                    return !action.name.empty() && m_nodes.at(action.name).get() == value;
                });
            if (!requested) { continue; }
            // 在平台调用前完整记录运行申请，部分 start 失败也必须尝试 stop。
            auto runner = m_node_runners.try_emplace(value);
            try { runner.first->second.insert(feature); }
            catch (...) {
                if (runner.first->second.empty()) { m_node_runners.erase(runner.first); }
                throw;
            }
            resources.running_nodes.push_back(value); // reserve 已完成，不再分配。
            if (runner.first->second.size() == 1) {
                status = start_node(*value);
                if (status != CONTROL_OK) { break; }
            }
        }
    } catch (...) {
        resources.runtime_failed = true;
        stop_feature_inner(feature);
        throw;
    }
    if (status != CONTROL_OK) {
        resources.runtime_failed = true;
        stop_feature_inner(feature);
        return status;
    }
    resources.running = true;
    return CONTROL_OK;
}

std::int8_t pipeline::stop_feature(std::string feature)
{
    control_lock lock(*this);
    if (!lock.owns_lock()) { return CONTROL_WOULD_BLOCK; }
    if (m_reconfiguration) { return CONTROL_INVALID_STATE; }
    if (feature.empty()) { return CONTROL_INVALID_ARGUMENT; }
    if (m_running || !m_preparing_feature.empty() || !m_cleanup_order.empty() ||
        m_releasing_resources || m_controlling_features) { return CONTROL_INVALID_STATE; }
    struct control_guard {
        bool& active;
        ~control_guard() { active = false; }
    } guard{m_controlling_features};
    m_controlling_features = true;
    return stop_feature_inner(feature);
}

std::int8_t pipeline::stop_feature_inner(const std::string& feature)
{
    auto entry = m_features.find(feature);
    if (entry == m_features.end()) { return CONTROL_OK; }
    auto& resources = entry->second;
    resources.running = false;
    resources.cleanup_status = CONTROL_OK;
    while (!resources.running_nodes.empty()) {
        auto* value = resources.running_nodes.back();
        auto runner = m_node_runners.find(value);
        if (runner == m_node_runners.end() || !runner->second.count(feature)) {
            resources.runtime_failed = true;
            resources.cleanup_status = CONTROL_INVALID_STATE;
            return resources.cleanup_status;
        }
        if (runner->second.size() == 1) {
            try { resources.cleanup_status = stop_node(*value); }
            catch (...) { resources.cleanup_status = CONTROL_INVALID_STATE; }
            if (resources.cleanup_status != CONTROL_OK) {
                resources.runtime_failed = true;
                return resources.cleanup_status;
            }
        }
        runner->second.erase(feature);
        if (runner->second.empty()) { m_node_runners.erase(runner); }
        resources.running_nodes.pop_back();
    }
    // runtime_failed 不在此清除：失败后必须 release，再 prepare，避免部分启停后直接重启。
    return CONTROL_OK;
}

}

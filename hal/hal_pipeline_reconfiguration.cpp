#include "hal_pipeline.h"
#include "utils/reconfiguration_timing.h"
#include <algorithm>
#include <utility>

namespace hal {

std::int8_t pipeline::validate_reconfiguration(reconfiguration_state& state)
{
    if (!m_initialized || m_running || !m_cleanup_order.empty() || !m_preparing_feature.empty() ||
        m_releasing_resources || m_controlling_features || m_node_users.size() != m_nodes.size()) {
        return CONTROL_INVALID_STATE;
    }
    if (state.plan.features.empty() || (state.plan.changes.empty() && state.plan.input_ready.empty())) {
        return CONTROL_INVALID_ARGUMENT;
    }
    for (const auto& change : state.plan.changes) {
        if (!change.apply || !change.rollback) { return CONTROL_INVALID_ARGUMENT; }
    }
    for (const auto& feature : state.plan.features) {
        if (feature.empty() || !state.features.insert(feature).second) { return CONTROL_INVALID_ARGUMENT; }
        const auto found = m_features.find(feature);
        if (found == m_features.end() || !found->second.prepared || found->second.runtime_failed ||
            found->second.cleanup_status != CONTROL_OK || found->second.pending_node) {
            return CONTROL_INVALID_STATE;
        }
        if (found->second.running) { state.running_features.insert(feature); }
    }
    std::set<node*> participating;
    std::size_t cleanup_count = 0;
    for (const auto& feature : state.features) {
        for (const auto& action : m_features.at(feature).actions) {
            if (action.restore) {
                if (action.configuration_key.empty()) { return CONTROL_INVALID_ARGUMENT; }
                ++cleanup_count;
            } else if (!action.name.empty()) { participating.insert(m_nodes.at(action.name).get()); }
        }
    }
    if (participating.empty() || cleanup_count != state.plan.cleanups.size()) {
        return CONTROL_INVALID_ARGUMENT;
    }
    // 不根据引用次数猜配置兼容性；首版要求每个共享申请者明确参加重配。
    for (const auto& item : m_nodes) {
        if (!participating.count(item.second.get())) { continue; }
        for (const auto& feature : m_node_users.at(item.first)) {
            if (!state.features.count(feature)) { return CONTROL_RESOURCE_BUSY; }
        }
    }
    std::set<resource_action*> replacements;
    for (const auto& update : state.plan.cleanups) {
        if (!state.features.count(update.feature) || update.key.empty() || !update.restore_on_release) {
            return CONTROL_INVALID_ARGUMENT;
        }
        auto& actions = m_features.at(update.feature).actions;
        auto found = std::find_if(actions.begin(), actions.end(), [&](const resource_action& action) {
            return action.restore && action.configuration_key == update.key;
        });
        if (found == actions.end() || !replacements.insert(&*found).second) { return CONTROL_INVALID_ARGUMENT; }
        state.cleanup_actions.push_back(&*found);
    }
    for (auto* value : order()) {
        if (!participating.count(value)) { continue; }
        state.nodes.push_back(value);
        const auto runners = m_node_runners.find(value);
        if (runners != m_node_runners.end()) {
            for (const auto& feature : runners->second) {
                if (!state.features.count(feature)) { return CONTROL_RESOURCE_BUSY; }
            }
            state.runners.emplace(value, runners->second);
        }
    }
    if (state.nodes.size() != participating.size()) { return CONTROL_INVALID_STATE; }
    std::set<node*> configured_nodes;
    for (const auto& configuration : state.plan.input_ready) {
        const auto found = m_nodes.find(configuration.node_name);
        if (found == m_nodes.end() || !participating.count(found->second.get()) ||
            !configuration.apply || !configuration.restore ||
            !configured_nodes.insert(found->second.get()).second) { return CONTROL_INVALID_ARGUMENT; }
    }
    for (std::size_t i = 0; i < m_edges.size(); ++i) {
        const auto& connection = m_edges[i];
        if (!participating.count(connection.out->owner()) && !participating.count(connection.in->owner())) { continue; }
        if (!participating.count(connection.out->owner()) || !participating.count(connection.in->owner())) {
            return CONTROL_RESOURCE_BUSY;
        }
        if (!connection.binding_active) { return CONTROL_INVALID_STATE; }
        for (const auto& feature : connection.users) {
            if (!state.features.count(feature)) { return CONTROL_RESOURCE_BUSY; }
        }
        state.edges.push_back(i);
    }
    // 在开始停流之前预留恢复运行记录，避免节点启动后 push_back 再分配。
    for (const auto& feature : state.features) {
        m_features.at(feature).running_nodes.reserve(state.nodes.size());
    }
    return CONTROL_OK;
}

std::int8_t pipeline::invoke_configuration(const std::function<std::int8_t()>& callback)
{
    try {
        external_call unlocked(*this);
        return callback();
    } catch (...) { return CONTROL_INVALID_STATE; }
}

std::int8_t pipeline::stop_reconfiguration_nodes()
{
    sv_utils::reconfiguration_timing timing("stop_nodes");
    auto& state = *m_reconfiguration;
    for (const auto& feature : state.features) { m_features.at(feature).running = false; }
    // 对整个参与子图统一先停上游，不能逐 feature 停止而让共享源继续推给已停消费者。
    for (auto* value : state.nodes) {
        auto runner = m_node_runners.find(value);
        if (runner == m_node_runners.end() || runner->second.empty()) { continue; }
        std::int8_t status;
        try { status = stop_node(*value); }
        catch (...) { status = CONTROL_INVALID_STATE; }
        if (status != CONTROL_OK) { return timing.finish(status); }
        for (const auto& feature : runner->second) {
            auto& nodes = m_features.at(feature).running_nodes;
            nodes.erase(std::remove(nodes.begin(), nodes.end(), value), nodes.end());
        }
        m_node_runners.erase(runner);
    }
    return timing.finish(CONTROL_OK);
}

std::int8_t pipeline::configure_input_ready_node(node& value, bool restoring)
{
    for (const auto& configuration : m_reconfiguration->plan.input_ready) {
        if (m_nodes.at(configuration.node_name).get() != &value) { continue; }
        return invoke_configuration(restoring ? configuration.restore : configuration.apply);
    }
    return CONTROL_OK;
}

std::int8_t pipeline::set_reconfiguration_bindings(bool connected, bool restoring)
{
    sv_utils::reconfiguration_timing timing(connected ? (restoring ? "restore_bindings" : "connect_bindings") : "disconnect_bindings");
    auto& state = *m_reconfiguration;
    for (std::size_t n = 0; n < state.nodes.size(); ++n) {
        auto* value = connected ? state.nodes[n] : state.nodes[state.nodes.size() - 1 - n];
        if (connected) {
            // 拓扑保证上游已连接到当前节点，当前节点尚未连接任何下游。
            const auto configured = configure_input_ready_node(*value, restoring);
            if (configured != CONTROL_OK) { return timing.finish(configured); }
        }
        for (const auto index : state.edges) {
            auto& connection = m_edges[index];
            if ((connected ? connection.out->owner() : connection.in->owner()) != value ||
                connection.binding_active == connected) { continue; }
            std::int8_t status;
            // 与普通 connect_inner 一致：返回错误不保留本次连接登记；
            // 抛异常时不能确认是否部分完成，先登记供恢复流程拆除。
            if (connected) { connection.binding_active = true; }
            try {
                external_call unlocked(*this);
                status = connected
                    ? connection.out->owner()->connect_next(*connection.in->owner(), connection.out->index(), connection.in->index())
                    : connection.out->owner()->disconnect_next(*connection.in->owner(), connection.out->index(), connection.in->index());
            } catch (...) { return timing.finish(CONTROL_INVALID_STATE); }
            if (connected && status != CONTROL_OK) { connection.binding_active = false; }
            if (status != CONTROL_OK) { return timing.finish(status); }
            connection.binding_active = connected;
        }
    }
    return timing.finish(CONTROL_OK);
}

std::int8_t pipeline::restart_reconfiguration_nodes()
{
    sv_utils::reconfiguration_timing timing("restart_nodes");
    auto& state = *m_reconfiguration;
    for (auto it = state.nodes.rbegin(); it != state.nodes.rend(); ++it) {
        auto* value = *it;
        const auto saved = state.runners.find(value);
        if (saved == state.runners.end() || saved->second.empty()) { continue; }
        // 先完整记录运行申请，start 部分失败时恢复流程才能停止这个节点。
        auto users = saved->second;
        if (!m_node_runners.emplace(value, std::move(users)).second) { return timing.finish(CONTROL_INVALID_STATE); }
        for (const auto& feature : saved->second) { m_features.at(feature).running_nodes.push_back(value); }
        std::int8_t status;
        try { status = start_node(*value); }
        catch (...) { status = CONTROL_INVALID_STATE; }
        if (status != CONTROL_OK) { return timing.finish(status); }
    }
    for (const auto& feature : state.features) {
        auto& resource = m_features.at(feature);
        resource.running = state.running_features.count(feature) != 0;
        resource.runtime_failed = false;
        resource.cleanup_status = CONTROL_OK;
    }
    return timing.finish(CONTROL_OK);
}

void pipeline::finish_reconfiguration()
{
    auto retired = std::move(m_reconfiguration);
    // 回调捕获的对象可能析构并查询 pipeline，不持状态锁释放。
    external_call unlocked(*this);
    retired.reset();
    return;
}

std::int8_t pipeline::recover_reconfiguration()
{
    sv_utils::reconfiguration_timing timing("rollback");
    std::int8_t status;
    try {
        status = stop_reconfiguration_nodes();
        if (status == CONTROL_OK) { status = set_reconfiguration_bindings(false); }
        auto& state = *m_reconfiguration;
        while (status == CONTROL_OK && state.rollback_count) {
            status = invoke_configuration(state.plan.changes[state.rollback_count - 1].rollback);
            if (status == CONTROL_OK) { --state.rollback_count; }
        }
        if (status == CONTROL_OK) { status = set_reconfiguration_bindings(true, true); }
        if (status == CONTROL_OK) { status = restart_reconfiguration_nodes(); }
    } catch (...) { status = CONTROL_INVALID_STATE; }
    if (status == CONTROL_OK) { finish_reconfiguration(); }
    else { m_reconfiguration->cleanup_status = status; }
    return timing.finish(status);
}

std::int8_t pipeline::reconfigure_features(reconfiguration_plan plan)
{
    // 局部计划在控制锁之后析构，拒绝请求时也不持状态锁析构回调。
    auto state = std::make_unique<reconfiguration_state>();
    state->plan = std::move(plan);
    control_lock lock(*this);
    if (!lock.owns_lock()) { return CONTROL_WOULD_BLOCK; }
    return reconfigure_features_inner(state);
}

std::int8_t pipeline::reconfigure_features_inner(std::unique_ptr<reconfiguration_state>& state)
{
    if (m_reconfiguration) { return CONTROL_INVALID_STATE; }
    const auto validated = validate_reconfiguration(*state);
    if (validated != CONTROL_OK) { return validated; }
    m_reconfiguration = std::move(state);
    sv_utils::reconfiguration_timing timing("pipeline_total");
    std::int8_t status;
    try {
        status = stop_reconfiguration_nodes();
        if (status == CONTROL_OK) { status = set_reconfiguration_bindings(false); }
        for (std::size_t i = 0; status == CONTROL_OK && i < m_reconfiguration->plan.changes.size(); ++i) {
            m_reconfiguration->rollback_count = i + 1;
            status = invoke_configuration(m_reconfiguration->plan.changes[i].apply);
        }
        if (status == CONTROL_OK) { status = set_reconfiguration_bindings(true); }
        if (status == CONTROL_OK) { status = restart_reconfiguration_nodes(); }
    } catch (...) { status = CONTROL_INVALID_STATE; }
    if (status != CONTROL_OK) {
        recover_reconfiguration();
        return timing.finish(status);
    }
    // 无分配提交：连接和启停全部成功后，才替换未来 release 所执行的配置恢复。
    for (std::size_t i = 0; i < m_reconfiguration->cleanup_actions.size(); ++i) {
        m_reconfiguration->cleanup_actions[i]->restore.swap(m_reconfiguration->plan.cleanups[i].restore_on_release);
    }
    finish_reconfiguration();
    return timing.finish(CONTROL_OK);
}

std::int8_t pipeline::retry_reconfiguration()
{
    control_lock lock(*this);
    if (!lock.owns_lock()) { return CONTROL_WOULD_BLOCK; }
    return m_reconfiguration ? recover_reconfiguration() : CONTROL_OK;
}

std::int8_t pipeline::reconfiguration_status() const
{
    std::lock_guard<std::mutex> lock(m_state_mutex);
    return m_reconfiguration ? m_reconfiguration->cleanup_status : CONTROL_OK;
}

}

#ifndef HAL_PIPELINE_H
#define HAL_PIPELINE_H
#include "hal_base_node.h"
#include "hal_pipeline_backend.h"
#include <atomic>
#include <cstddef>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>
namespace hal {
// 控制操作互斥，冲突/重入返回 WOULD_BLOCK；查询保护内部状态。
// 不转发数据，不管理图像缓冲。对象销毁前调用方仍须结束所有并发访问。
class pipeline {
public:
    pipeline() = default;
    // 创建时确定执行方式；运行过程中不替换 backend。
    explicit pipeline(std::unique_ptr<pipeline_backend> backend);
    ~pipeline();
    pipeline(const pipeline&) = delete;
    pipeline& operator=(const pipeline&) = delete;
    std::int8_t init(); // 负责 pipeline 自身的资源申请、初始化
    std::int8_t deinit(); // 负责 pipeline 自身的资源释放、反初始化
    std::int8_t start();
    std::int8_t stop();
    std::int8_t pause();
    std::int8_t resume();
    // node 由调用者先 init；允许已初始化但未运行的 pipeline 登记新节点。
    std::int8_t add_node(std::string name, std::shared_ptr<node> value);
    std::int8_t remove_node(std::string name);

    /*
    clear_nodes
        清空所有节点，包括：
        1. stop其工作。比如某些node内部可能会创建一些线程，stop会通知其释放线程。
        2. disconnect 所有连接。断开所有节点之间的连接。
        3. 调用各个node的deinit方法。比如某些node内部可能会创建一些资源，deinit会通知其释放这些资源。
        4. 删除记录。比如node在pipeline内部已经被某个std::list 或者 std::vector记录了，那么要删除这些记录。
        这个函数与其说是功能，更像是一种语法糖，把用户可能要集中调用的几个操作封装到一起。
    */
    std::int8_t clear_nodes();

    std::shared_ptr<node> get_node(std::string name);
    // 建立逻辑连接；不因 connect 开始传帧，实际导通由节点 start 控制。
    std::int8_t connect(hal_node_port_out* out, hal_node_port_in* in);
    std::int8_t disconnect(hal_node_port_out* out, hal_node_port_in* in);

    // 按功能准备资源。创建回调返回未 init 的节点，仅节点首次申请时调用。
    // 回调同步执行；控制重入返回忙。request 仅限本次回调所在的线程及作用域。
    // 节点名称代表配置一致的同一资源。
    // 任一步请求失败都会自动撤回本次准备，不能以回调最终返回 0 掩盖错误。
    // 返回准备原始错误；失败后还须查询 feature_cleanup_status，检查内部撤回是否完成。
    using node_creator = std::function<std::shared_ptr<node>()>;
    class resource_request {
    public:
        resource_request(const resource_request&) = delete;
        resource_request& operator=(const resource_request&) = delete;
        std::int8_t acquire_node(const std::string& name, const node_creator& create);
        std::int8_t connect(const std::string& upstream, std::uint32_t output,
                            const std::string& downstream, std::uint32_t input);
        // 对已申请节点执行可撤回配置；restore 在 release/准备失败时逆序执行。
        // 先记录 restore 再执行 apply，部分失败也须恢复；恢复失败保留记录供重试。
        // 回调不得保存 request，不得再次控制 pipeline；须由调用方保证配置独占。
        std::int8_t configure(const std::function<std::int8_t()>& apply,
                              const std::function<std::int8_t()>& restore);
    private:
        friend class pipeline;
        resource_request(pipeline& owner, const std::string& feature)
            : m_owner(owner), m_feature(feature) {}
        pipeline& m_owner;
        std::string m_feature;
        std::int8_t m_status = CONTROL_OK;
        bool m_in_request = false;
    };
    std::int8_t prepare_feature(std::string feature,
                               const std::function<std::int8_t(resource_request&)>& prepare);
    // 已准备和回退未完成的功能均可释放；失败保留申请记录，允许重试。
    std::int8_t release_feature(std::string feature);
    std::int8_t start_feature(std::string feature);
    std::int8_t stop_feature(std::string feature);
    std::size_t node_running_count(const std::string& name) const;
    std::int8_t feature_cleanup_status(const std::string& feature) const;
    std::size_t node_reference_count(const std::string& name) const;
    std::size_t connection_reference_count(const std::string& upstream, std::uint32_t output,
                                           const std::string& downstream, std::uint32_t input) const;
    // 允许其他功能运行时 prepare/release；平台按具体配置/绑定操作判断是否支持。
    // release 先停止本功能，只撤回自身申请，不停止其他功能的共享资源。
    // 与旧 add_node/connect/clear_nodes/整图启停接口禁止混用。
private:
    // 公开控制入口先抢占控制权，再锁状态；内部函数不重复获取控制锁。
    class control_lock {
    public:
        explicit control_lock(pipeline& owner)
            : m_owner(owner), m_acquired(!owner.m_control_active.exchange(true)) {
            if (m_acquired) {
                try { state = std::unique_lock<std::mutex>(owner.m_state_mutex); }
                catch (...) { owner.m_control_active.store(false); throw; }
            }
        }
        ~control_lock() {
            if (m_acquired) { state.unlock(); m_owner.m_control_active.store(false); }
        }
        bool owns_lock() const { return m_acquired; }
    private:
        pipeline& m_owner;
        bool m_acquired;
        std::unique_lock<std::mutex> state;
    };
    // 调用方必须已持状态锁和控制权；外部代码可查询，但不能交叉修改 pipeline。
    class external_call {
    public:
        explicit external_call(pipeline& owner) : m_owner(owner) { m_owner.m_state_mutex.unlock(); }
        ~external_call() { m_owner.m_state_mutex.lock(); }
        external_call(const external_call&) = delete;
        external_call& operator=(const external_call&) = delete;
    private:
        pipeline& m_owner;
    };
    std::int8_t stop_inner();
    std::int8_t add_node_inner(std::string name, std::shared_ptr<node> value, bool reserved = false);
    std::int8_t connect_inner(hal_node_port_out* out, hal_node_port_in* in,
                              const std::string& feature = {});
    std::int8_t disconnect_inner(hal_node_port_out* out, hal_node_port_in* in);
    std::int8_t acquire_feature_node(const std::string& feature, const std::string& name,
                                    const node_creator& create);
    std::int8_t acquire_feature_connection(const std::string& feature,
                                          const std::string& upstream, std::uint32_t output,
                                          const std::string& downstream, std::uint32_t input);
    std::int8_t release_feature_inner(const std::string& feature);
    std::int8_t stop_feature_inner(const std::string& feature);
    std::int8_t start_node(node& value);
    std::int8_t stop_node(node& value);
    std::int8_t disconnect_all();
    struct edge {
        hal_node_port_out* out;
        hal_node_port_in* in;
        std::set<std::string> users;
    };
    struct resource_action {
        // restore 非空表示配置恢复；否则 name 非空为节点申请，其余为连接申请。
        std::string name;
        hal_node_port_out* out = nullptr;
        hal_node_port_in* in = nullptr;
        std::function<std::int8_t()> restore;
    };
    struct feature_resources {
        std::vector<resource_action> actions;
        // init 失败、尚未登记的对象也必须保留到清理成功。
        std::shared_ptr<node> pending_node;
        bool prepared = false;
        bool running = false;
        bool runtime_failed = false;
        // 保存下游到上游的运行申请顺序，stop 从尾部撤回。
        std::vector<node*> running_nodes;
        std::int8_t cleanup_status = CONTROL_OK;
    };
    std::vector<node*> order() const;
    std::map<std::string, std::shared_ptr<node>> m_nodes;
    std::vector<edge> m_edges;
    std::map<std::string, std::set<std::string>> m_node_users;
    std::map<std::string, feature_resources> m_features;
    std::map<node*, std::set<std::string>> m_node_runners;
    // 非空期间只允许当前 resource_request 发起申请，阻止回调重入控制操作。
    std::string m_preparing_feature;
    std::thread::id m_preparing_thread;
    bool m_releasing_resources = false;
    bool m_controlling_features = false;
    // 整组清理失败时保留原拓扑顺序，禁止再添加节点或启动。
    std::vector<node*> m_cleanup_order;
    std::unique_ptr<pipeline_backend> m_backend;
    bool m_initialized = false;
    bool m_running = false;
    std::atomic<bool> m_control_active{false};
    mutable std::mutex m_state_mutex;
};
}
#endif

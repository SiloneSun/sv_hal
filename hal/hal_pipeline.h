#ifndef HAL_PIPELINE_H
#define HAL_PIPELINE_H
#include "hal_base_node.h"
#include "hal_pipeline_backend.h"
#include <cstddef>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>
namespace hal {
// 控制操作由调用方串行执行；不转发数据，不管理图像缓冲。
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
    // 回调同步执行且不得重入控制接口；节点名称代表配置一致的同一资源。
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
    private:
        friend class pipeline;
        resource_request(pipeline& owner, const std::string& feature)
            : m_owner(owner), m_feature(feature) {}
        pipeline& m_owner;
        std::string m_feature;
        std::int8_t m_status = CONTROL_OK;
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
    // 运行时不改图；release 先停止自身，有其他运行使用者时返回 WOULD_BLOCK。
    // 与旧 add_node/connect/clear_nodes/整图启停接口禁止混用。
private:
    std::int8_t add_node_inner(std::string name, std::shared_ptr<node> value);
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
    bool has_feature_runners() const;
    std::int8_t start_node(node& value);
    std::int8_t stop_node(node& value);
    std::int8_t disconnect_all();
    struct edge {
        hal_node_port_out* out;
        hal_node_port_in* in;
        std::set<std::string> users;
    };
    struct resource_action {
        std::string name; // 非空表示节点申请；否则表示下面的端口连接申请。
        hal_node_port_out* out = nullptr;
        hal_node_port_in* in = nullptr;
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
    bool m_releasing_resources = false;
    bool m_controlling_features = false;
    // 整组清理失败时保留原拓扑顺序，禁止再添加节点或启动。
    std::vector<node*> m_cleanup_order;
    std::unique_ptr<pipeline_backend> m_backend;
    bool m_initialized = false;
    bool m_running = false;
};
}
#endif

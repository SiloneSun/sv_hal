#ifndef HAL_PIPELINE_H
#define HAL_PIPELINE_H
#include "hal_base_node.h"
#include "hal_audio.h"
#include "hal_pipeline_backend.h"
#include "hal_node_identity.h"
#include "hal_pipeline_preview.h"
#include "hal_pipeline_recording.h"
#include "hal_pipeline_uvc.h"
#include "hal_pipeline_video_reconfiguration.h"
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
class node_factory;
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
    bool is_initialized() const; // 仅查询App管理的初始化状态，不代替准备/运行检查。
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
    std::shared_ptr<node> get_node(HW_TYPE type, node_id id) {
        return get_node(make_node_name(type, id));
    }
    // 建立逻辑连接；不因 connect 开始传帧，实际导通由节点 start 控制。
    std::int8_t connect(hal_node_port_out* out, hal_node_port_in* in);
    std::int8_t disconnect(hal_node_port_out* out, hal_node_port_in* in);

    // 按功能准备资源。创建回调返回未 init 的节点，仅节点首次申请时调用。
    // 回调同步执行；控制重入返回忙。request 仅限本次回调所在的线程及作用域。
    // 节点名称代表配置一致的同一资源。
    // 任一步请求失败都会自动撤回本次准备，不能以回调最终返回 0 掩盖错误。
    // 返回准备原始错误；失败后还须查询 feature_cleanup_status，检查内部撤回是否完成。
    using node_creator = std::function<std::shared_ptr<node>()>;
    using node_result_creator = std::function<node_creation_result()>;
    class resource_request {
    public:
        resource_request(const resource_request&) = delete;
        resource_request& operator=(const resource_request&) = delete;
        std::int8_t acquire_node(const std::string& name, const node_creator& create);
        // 不持有 factory：调用方提供带状态的创建回调。
        std::int8_t acquire_node(HW_TYPE type, node_id id, const node_result_creator& create);
        std::int8_t connect(HW_TYPE upstream, node_id upstream_id, std::uint32_t output,
                            HW_TYPE downstream, node_id downstream_id, std::uint32_t input);
        std::int8_t connect(const std::string& upstream, std::uint32_t output,
                            const std::string& downstream, std::uint32_t input);
        // 对已申请节点执行可撤回配置；restore 在 release/准备失败时逆序执行。
        // 先记录 restore 再执行 apply，部分失败也须恢复；恢复失败保留记录供重试。
        // 回调不得保存 request，不得再次控制 pipeline；须由调用方保证配置独占。
        std::int8_t configure(const std::function<std::int8_t()>& apply,
                              const std::function<std::int8_t()>& restore);
        // 同一 feature 内 key 唯一；需要参与重配的配置必须用具名入口登记。
        std::int8_t configure(std::string key, const std::function<std::int8_t()>& apply,
                              const std::function<std::int8_t()>& restore);
    private:
        friend class pipeline;
        std::int8_t acquire_named_node(const std::string& name, const node_result_creator& create);
        resource_request(pipeline& owner, const std::string& feature)
            : m_owner(owner), m_feature(feature) {}
        pipeline& m_owner;
        std::string m_feature;
        std::int8_t m_status = CONTROL_OK;
        bool m_in_request = false;
    };
    std::int8_t prepare_feature(std::string feature,
                               const std::function<std::int8_t(resource_request&)>& prepare);
    // 预览需求由pipeline侧解析/组织；factory仅负责创建具体实现，不被pipeline拥有。
    // resolve不申请feature，service随后按source()完成原有业务许可/配置协调。
    int resolve_preview(node_factory& factory, const preview_request& request, preview_preparation& output);
    // 消费同一pipeline/线程的上下文；实际通过preview feature准备，不自动start。
    // 成功替换result；失败保留result及原有feature清理/重试语义。
    int prepare_preview(preview_preparation&& preparation, preview_result& result);
    // 与预览一致：先解析并由App协调旧业务，再消费同图/同线程的一次性上下文。
    int resolve_recording(node_factory& factory, const recording_pipeline_request& request, recording_preparation& output);
    int prepare_recording(recording_preparation&& preparation, recording_pipeline_result& result);
    // 主机选定规格后才调用；不注册USB回调、不替代uvc_device::prepare。
    // resolve先完成能力预检，App协调预热/预览后再prepare；只准备媒体feature，不自动start。
    int resolve_uvc_stream(node_factory& factory, const uvc_stream_config& config, uvc_stream_preparation& output);
    int prepare_uvc_stream(uvc_stream_preparation&& preparation, uvc_stream_pipeline_result& result);
    // 音频需求由pipeline组织公共采集源→USB sink；不自动start，不注册USB。
    int prepare_uac(node_factory& factory, const audio_config& config);
    // 共享当前运行的UVC完整编码规格，不配置或重启已有视频节点。
    int prepare_av_recording(node_factory&, const std::string& path, const audio_config&);
    // 已准备和回退未完成的功能均可释放；失败保留申请记录，允许重试。
    std::int8_t release_feature(std::string feature);
    std::int8_t start_feature(std::string feature);
    std::int8_t stop_feature(std::string feature);
    struct configuration_change {
        std::function<std::int8_t()> apply;
        // apply 即使部分失败/抛异常也会执行 rollback；允许失败后重试。
        std::function<std::int8_t()> rollback;
    };
    struct configuration_cleanup {
        std::string feature;
        std::string key;
        // 重配成功后替换原具名配置的释放操作，不是本次失败回退操作。
        std::function<std::int8_t()> restore_on_release;
    };
    struct input_ready_configuration {
        // pipeline 登记的节点名称，可用 make_node_name(type, id) 生成。
        std::string node_name;
        // 该节点全部输入连接已恢复、所有输出尚未连接且尚未启动时调用。
        std::function<std::int8_t()> apply;
        // 恢复旧配置时在同一时机执行。即使 apply 未执行也可能调用，
        // 每次恢复重试都可能再次执行，必须是可重复的旧配置设置操作。
        // 不是释放资源/递减计数的撤销函数；失败保持节点停止以供重试。
        std::function<std::int8_t()> restore;
    };
    struct reconfiguration_plan {
        // 声明允许暂停/重配的全部 feature；遗漏共享节点使用者则拒绝。
        // App 须先检查业务许可（例如正在录像不能参加 Sensor 换档）。
        std::vector<std::string> features;
        std::vector<configuration_change> changes;
        // 每个参与 feature 的具名配置必须恰好有一条更新，即使保持原恢复逻辑。
        std::vector<configuration_cleanup> cleanups;
        // 每节点最多一项；按拓扑而非列表顺序执行。可单独使用此阶段。
        std::vector<input_ready_configuration> input_ready;
    };
    // 首版拓扑及 HAL 对象固定：不新增/删除节点、逻辑连接或申请。
    // 暂停参与功能的全部节点、解除 adaptor 连接、应用配置、恢复连接和运行。
    // 回调只可重配参与节点及内部 BSP；不得异步使用、调用 pipeline 控制、
    // 修改其他节点、切换拓扑或留存临时引用；需要重建的模块仍用同一 HAL 对象。
    // 成功才替换 release 恢复记录；失败返回原错误，并尝试恢复旧配置和运行。
    // 查询 reconfiguration_status 可区分已恢复和仍待恢复，后者只可重试恢复。
    // 恢复未完成时 pipeline 会保存回调，捕获对象须存活到恢复完成/析构。
    // connect 返回错误须不保留本次连接；抛异常时状态不明，保留记录供拆除。
    // disconnect 失败不解释为“已经断开”，仍保留错误以供重试。
    std::int8_t reconfigure_features(reconfiguration_plan plan);
    // App声明视频业务配置；查询、生成计划及执行保持同一次控制权。
    video_reconfiguration_result reconfigure_video(const video_reconfiguration_request& request);
    std::int8_t retry_reconfiguration();
    std::int8_t reconfiguration_status() const;
    std::size_t node_running_count(const std::string& name) const;
    // 只读管理状态快照，不查询硬件；exists用于区分无申请与失败后仍待清理。
    struct feature_status {
        bool exists = false;
        bool prepared = false;
        bool running = false;
        bool runtime_failed = false;
        bool runtime_active = false;
        std::int8_t cleanup_status = CONTROL_OK;
    };
    feature_status get_feature_status(const std::string& feature) const;
    std::int8_t feature_cleanup_status(const std::string& feature) const;
    std::size_t node_reference_count(const std::string& name) const;
    std::size_t connection_reference_count(const std::string& upstream, std::uint32_t output,
                                           const std::string& downstream, std::uint32_t input) const;
    // 允许其他功能运行时 prepare/release；平台按具体配置/绑定操作判断是否支持。
    // release 先停止本功能，只撤回自身申请，不停止其他功能的共享资源。
    // 与旧 add_node/connect/clear_nodes/整图启停接口禁止混用。
private:
    struct reconfiguration_state;
    std::int8_t validate_reconfiguration(reconfiguration_state& state);
    std::int8_t reconfigure_features_inner(std::unique_ptr<reconfiguration_state>& state);
    std::int8_t stop_reconfiguration_nodes();
    std::int8_t set_reconfiguration_bindings(bool connected, bool restoring = false);
    std::int8_t configure_input_ready_node(node& value, bool restoring);
    std::int8_t restart_reconfiguration_nodes();
    std::int8_t recover_reconfiguration();
    std::int8_t invoke_configuration(const std::function<std::int8_t()>& callback);
    void finish_reconfiguration();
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
    std::int8_t prepare_feature_inner(std::string feature,
        const std::function<std::int8_t(resource_request&)>& prepare);
    std::int8_t stop_inner();
    std::int8_t add_node_inner(std::string name, std::shared_ptr<node> value, bool reserved = false);
    std::int8_t connect_inner(hal_node_port_out* out, hal_node_port_in* in,
                              const std::string& feature = {});
    std::int8_t disconnect_inner(hal_node_port_out* out, hal_node_port_in* in);
    std::int8_t acquire_feature_node(const std::string& feature, const std::string& name,
                                    const node_result_creator& create);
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
        bool binding_active = true; // 仅重配时可与保留的逻辑边暂时分离。
    };
    struct resource_action {
        // restore 非空表示配置恢复；否则 name 非空为节点申请，其余为连接申请。
        std::string name;
        hal_node_port_out* out = nullptr;
        hal_node_port_in* in = nullptr;
        std::function<std::int8_t()> restore;
        std::string configuration_key;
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
    struct reconfiguration_state {
        reconfiguration_plan plan;
        std::set<std::string> features;
        std::vector<node*> nodes; // 上游到下游。
        std::vector<std::size_t> edges; // m_edges 在重配/恢复期间不能改变。
        std::map<node*, std::set<std::string>> runners;
        std::set<std::string> running_features;
        std::vector<resource_action*> cleanup_actions;
        std::size_t rollback_count = 0;
        std::int8_t cleanup_status = CONTROL_WOULD_BLOCK;
    };
    std::vector<node*> order() const;
    std::map<std::string, std::shared_ptr<node>> m_nodes;
    std::vector<edge> m_edges;
    std::map<std::string, std::set<std::string>> m_node_users;
    std::map<std::string, feature_resources> m_features;
    std::map<node*, std::set<std::string>> m_node_runners;
    std::unique_ptr<reconfiguration_state> m_reconfiguration;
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

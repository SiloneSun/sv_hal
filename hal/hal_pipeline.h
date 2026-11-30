#ifndef HAL_PIPELINE_H
#define HAL_PIPELINE_H
#include "hal_base_node.h"
#include "hal_pipeline_backend.h"
#include <map>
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
private:
    std::int8_t start_node(node& value);
    std::int8_t stop_node(node& value);
    std::int8_t disconnect_all();
    struct edge { hal_node_port_out* out; hal_node_port_in* in; };
    std::vector<node*> order() const;
    std::map<std::string, std::shared_ptr<node>> m_nodes;
    std::vector<edge> m_edges;
    // 整组清理失败时保留原拓扑顺序，禁止再添加节点或启动。
    std::vector<node*> m_cleanup_order;
    std::unique_ptr<pipeline_backend> m_backend;
    bool m_initialized = false;
    bool m_running = false;
};
}
#endif

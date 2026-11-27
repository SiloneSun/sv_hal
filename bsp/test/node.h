#ifndef TEST_BSP_NODE_H
#define TEST_BSP_NODE_H
#include <cstdint>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <vector>
#include "media_info.h"
namespace test_bsp {
// 仅 BSP 使用。已发布帧只读；生产者须等全部消费者释放后才可改写。
struct frame_buffer {
    explicit frame_buffer(std::size_t bytes) : bytes(bytes) {}
    // 引用计数决定是否仍在使用；读写锁补充跨线程内存访问的同步。
    mutable std::shared_mutex access_mutex;
    std::vector<std::uint8_t> bytes;
};
struct frame {
    std::shared_ptr<const frame_buffer> buffer;
    std::uint64_t sequence=0;
    std::uint64_t timestamp_us=0;
};
// 测试软件后端专用。其他平台可以继续使用各自 element 框架。
class node : public std::enable_shared_from_this<node> {
public:
    node(bool input, bool output) : m_input(input),m_output(output) {}
    virtual ~node() = default;
    virtual int init() = 0;
    virtual int deinit() = 0;
    virtual int start() = 0;
    virtual int stop() = 0;
    // 所有 BSP 节点共用的端口查询接口；参数值由具体节点提供。
    // 不存在的端口返回 -2，无有效上游返回 -4，未实现输出查询返回 -1。
    // 失败不修改 info；输入信息沿绑定关系查询，不另存格式副本。
    virtual int get_input_media_info(std::uint32_t port_index, media_info& info) const;
    virtual int get_output_media_info(std::uint32_t port_index, media_info& info) const;
    virtual bool data_callback(const frame&) { return false; }
    // 参与绑定的节点由 shared_ptr 管理；连接操作由控制线程串行执行。
    int connect_next(const std::shared_ptr<node>& next);
    int disconnect_next(const std::shared_ptr<node>& next);
protected:
    void dispatch_frame(const frame& value);
private:
    bool m_input,m_output;
    mutable std::mutex m_links_mutex;
    std::vector<std::weak_ptr<node>> m_next;
    std::weak_ptr<node> m_previous;
};
}
#endif

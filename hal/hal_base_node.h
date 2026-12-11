#ifndef HAL_BASE_NODE_H
#define HAL_BASE_NODE_H
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>
#include "hal_status.h"
#include "hal_node_port.h"
namespace hal {
class pipeline;
class node {
public:
    node(std::uint32_t inputs = 0, std::uint32_t outputs = 0);
    virtual ~node();
    node(const node&) = delete;
    node& operator=(const node&) = delete;
    // init/connect 只准备资源和连接，不能因此向下游传帧。
    // start 才导通数据；stop 停流并保留资源、逻辑连接，供再次 start。
    // adaptor 可按平台需要提前准备底层连接，或将实际绑定延迟到 start。
    virtual std::int8_t init() = 0;
    virtual std::int8_t deinit() = 0;
    virtual std::int8_t start() { return CONTROL_UNSUPPORTED; }
    virtual std::int8_t stop() { return CONTROL_UNSUPPORTED; }
    virtual std::int8_t pause() { return CONTROL_UNSUPPORTED; }
    virtual std::int8_t resume() { return CONTROL_UNSUPPORTED; }
    hal_node_port_in* get_inport(std::uint32_t index = 0);
    hal_node_port_out* get_outport(std::uint32_t index = 0);
    // 同步定制控制：HAL 不解释协议，返回后不再访问 payload。
    virtual std::int32_t custom_process(std::uint32_t command, void* payload,
                                       std::uint32_t payload_size);
protected:
    // 由 adaptor 覆盖并获取实际端口信息；App 经 port 查询。
    virtual std::int32_t get_input_media_info(std::uint32_t, media_info&) const
    { return CONTROL_UNSUPPORTED; }
    virtual std::int32_t get_output_media_info(std::uint32_t, media_info&) const
    { return CONTROL_UNSUPPORTED; }
    // 仅 pipeline 可以发起公共连接变更；适配实现负责实际绑定。
    // 返回非零须撤回本次连接登记及对下游的绑定，不留待 disconnect 的连接。
    // 平台输出使能等内部残留仍由 adaptor 自身清理；不能让 HAL 误认绑定成功。
    // 抛异常表示完成状态不明，pipeline 会保留清理记录并尝试 disconnect。
    virtual std::int8_t connect_next(node&, std::uint32_t, std::uint32_t)
    { return CONTROL_UNSUPPORTED; }
    virtual std::int8_t disconnect_next(node&, std::uint32_t, std::uint32_t)
    { return CONTROL_UNSUPPORTED; }
private:
    friend class pipeline;
    friend class hal_node_port_in;
    friend class hal_node_port_out;
    // 不同 pipeline 并发登记同一实例时，只有一个可以取得归属。
    std::atomic<pipeline*> m_pipeline{nullptr};
    std::vector<std::unique_ptr<hal_node_port_in>> m_inputs;
    std::vector<std::unique_ptr<hal_node_port_out>> m_outputs;
};
}
#endif

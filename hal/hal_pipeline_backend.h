#ifndef HAL_PIPELINE_BACKEND_H
#define HAL_PIPELINE_BACKEND_H

#include <cstdint>

namespace hal {
class node;

// 可选的平台执行接口。HAL 决定节点顺序、回滚和状态，backend 只执行指定节点。
// start 失败时必须清理本节点已启动的内部模块；stop 必须允许失败后重试。
// backend 不保留 node 引用，不接管连接、拆链和 node 的 init/deinit。
class pipeline_backend {
public:
    virtual ~pipeline_backend() = default;
    virtual std::int8_t start_node(node& value) = 0;
    virtual std::int8_t stop_node(node& value) = 0;
};
}
#endif

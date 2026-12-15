#ifndef HAL_NODE_IDENTITY_H
#define HAL_NODE_IDENTITY_H

#include "hardware_type.h"
#include "hal_status.h"
#include <memory>
#include <cstdint>
#include <string>

namespace hal {

// 逻辑实例编号，不等同于平台 device/channel 编号。
using node_id = std::uint32_t;

class node;
// 通用创建结果供 factory、pipeline 创建回调共同使用。
struct node_creation_result {
    std::int32_t status = CONTROL_CREATION_FAILED;
    std::shared_ptr<node> value;
};

// 统一名称为 <type>_<id>。已知类型的所有 id 均可生成名称，
// 不查询平台支持情况、不预留资源。UNKNOWN 或非法类型返回空字符串。
// 平台支持范围和资源占用由 factory 在查询/创建阶段分别检查。
std::string make_node_name(HW_TYPE type, node_id id);

}
#endif

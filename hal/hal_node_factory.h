#ifndef HAL_NODE_FACTORY_H
#define HAL_NODE_FACTORY_H

#include <memory>
#include "hal_node_identity.h"
#include "hal_base_node.h"
#include "hal_pipeline_backend.h"
#include "hal_orientation_test.h"
#include "hal_gimbal.h"
#include "hal_audio.h"
#include "hal_uvc.h"

namespace hal {

// 默认逻辑实例；不代表平台设备编号。
constexpr node_id kDefaultNodeId = 0;

// HAL 只声明创建能力，不选择芯片或持有具体平台类型。
class node_factory {
public:
    virtual ~node_factory();
    // 独立设备工厂入口；无实现的平台返回空，不强行纳入视频节点。
    virtual std::unique_ptr<uvc_device> create_uvc(node_id = kDefaultNodeId) { return nullptr; }
    virtual std::unique_ptr<uac_device> create_uac() { return nullptr; }
    virtual std::unique_ptr<gimbal_hal> create_gimbal() { return nullptr; }
    // 只查询实现是否支持该身份，不分配、不预留资源。
    virtual std::int32_t query_node_support(HW_TYPE type, node_id id) const = 0;
    // 创建入口统一再次校验支持情况；成功返回未初始化的新实例。
    // 失败时 value 为空；资源冲突仍可在平台申请资源的 init 阶段返回。
    node_creation_result create_hal_adaptor(HW_TYPE type, node_id id);
    // 可选测试接口借用指针，寿命由factory保证；无实现的平台明确不可用。
    virtual orientation_test_control* get_orientation_test_control() { return nullptr; }
    // 默认不需要平台 backend；test/hisi 等工厂无需覆盖。
    virtual std::unique_ptr<pipeline_backend> create_pipeline_backend()
    { return nullptr; }

protected:
    node_factory();
    virtual node_creation_result create_node(HW_TYPE type, node_id id) = 0;
};

// 由构建时选中的适配层实现，每次调用创建独立工厂。
std::shared_ptr<node_factory> create_factory();

}
#endif

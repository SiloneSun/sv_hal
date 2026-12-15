#include "hal/hal_node_factory.h"
#include "hal_adaptor/hisi/hisi_factory.h"
#include <cstdlib>
#include <iostream>
#include <new>

namespace {
void check(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
    return;
}

class test_node final : public hal::node {
public:
    test_node() : node(0, 0) {}
    std::int8_t init() override { ++initializations; return hal::CONTROL_OK; }
    std::int8_t deinit() override { return hal::CONTROL_OK; }
    std::int8_t start() override { return hal::CONTROL_OK; }
    std::int8_t stop() override { return hal::CONTROL_OK; }
    int initializations = 0;
};

// 验证 HAL 工厂入口，不访问硬件。支持状态可以在查询后发生改变。
class test_factory final : public hal::node_factory {
public:
    bool supported = true;
    bool fail_allocation = false;
    bool return_empty = false;
    std::int32_t creation_status = hal::CONTROL_OK;
    int creations = 0;
    hal::node_id received_id = hal::kDefaultNodeId;
    std::int32_t query_node_support(hal::HW_TYPE type, hal::node_id id) const override {
        return supported && type == hal::HW_TYPE_SCL && id == hal::kDefaultNodeId ?
            hal::CONTROL_OK : hal::CONTROL_UNSUPPORTED;
    }
protected:
    hal::node_creation_result create_node(hal::HW_TYPE, hal::node_id id) override {
        ++creations;
        received_id = id;
        if (fail_allocation) { throw std::bad_alloc(); }
        return {creation_status, return_empty ? nullptr : std::make_shared<test_node>()};
    }
};
}

int main()
{
    test_factory factory;
    check(factory.query_node_support(hal::HW_TYPE_SCL, hal::kDefaultNodeId) == 0 &&
          factory.creations == 0, "query does not create or reserve a node");
    factory.supported = false;
    auto result = factory.create_hal_adaptor(hal::HW_TYPE_SCL, hal::kDefaultNodeId);
    check(result.status == hal::CONTROL_UNSUPPORTED && !result.value && factory.creations == 0,
          "creation rechecks support after an earlier successful query");
    factory.supported = true;
    result = factory.create_hal_adaptor(hal::HW_TYPE_SCL, 1);
    check(result.status == hal::CONTROL_UNSUPPORTED && !result.value && factory.creations == 0,
          "unsupported id is not replaced by default id");
    result = factory.create_hal_adaptor(hal::HW_TYPE_UNKNOWN, hal::kDefaultNodeId);
    check(result.status == hal::CONTROL_INVALID_ARGUMENT && !result.value,
          "invalid type is rejected");
    result = factory.create_hal_adaptor(hal::HW_TYPE_SCL, hal::kDefaultNodeId);
    auto node = std::dynamic_pointer_cast<test_node>(result.value);
    check(result.status == 0 && node && node->initializations == 0,
          "factory returns an uninitialized node");
    auto second = factory.create_hal_adaptor(hal::HW_TYPE_SCL, hal::kDefaultNodeId);
    check(second.status == 0 && second.value != result.value,
          "factory creates rather than caching pipeline instances");
    factory.creation_status = hal::CONTROL_RESOURCE_BUSY;
    result = factory.create_hal_adaptor(hal::HW_TYPE_SCL, hal::kDefaultNodeId);
    check(result.status == hal::CONTROL_RESOURCE_BUSY && !result.value,
          "preserve resource conflict and discard an erroneous payload");
    factory.creation_status = hal::CONTROL_OK;
    factory.return_empty = true;
    result = factory.create_hal_adaptor(hal::HW_TYPE_SCL, hal::kDefaultNodeId);
    check(result.status == hal::CONTROL_CREATION_FAILED && !result.value,
          "empty success is a creation failure");
    factory.fail_allocation = true;
    result = factory.create_hal_adaptor(hal::HW_TYPE_SCL, hal::kDefaultNodeId);
    check(result.status == hal::CONTROL_NO_MEMORY && !result.value,
          "allocation failure is reported");
    factory.fail_allocation = false;
    factory.return_empty = false;
    check(factory.create_hal_adaptor(hal::HW_TYPE_SCL, hal::kDefaultNodeId).value &&
          factory.received_id == hal::kDefaultNodeId, "explicit creation passes the requested instance id");
    hal_adaptor::hisi_factory hisi;
    check(hisi.query_node_support(hal::HW_TYPE_SENSOR, hal::kDefaultNodeId) ==
          hal::CONTROL_UNSUPPORTED, "unimplemented platform reports unsupported");
    result = hisi.create_hal_adaptor(hal::HW_TYPE_SENSOR, hal::kDefaultNodeId);
    check(result.status == hal::CONTROL_UNSUPPORTED && !result.value,
          "unimplemented platform cannot create nodes");
    return 0;
}

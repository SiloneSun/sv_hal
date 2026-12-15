#include "test_factory.h"
#include "test_sensor.h"
#include "test_isp.h"
#include "test_scl.h"
#include "test_frame_sink.h"
#include "utils/logging.h"

namespace hal_adaptor {

test_factory::test_factory() = default;
test_factory::~test_factory() = default;

std::int32_t test_factory::query_node_support(hal::HW_TYPE type, hal::node_id id) const
{
    if (type <= hal::HW_TYPE_UNKNOWN || type > hal::HW_TYPE_BITSTREAM_SINK) {
        return hal::CONTROL_INVALID_ARGUMENT;
    }
    if (id != hal::kDefaultNodeId) { return hal::CONTROL_UNSUPPORTED; }
    switch (type) {
    case hal::HW_TYPE_SENSOR:
    case hal::HW_TYPE_ISP:
    case hal::HW_TYPE_SCL:
    case hal::HW_TYPE_FRAME_SINK:
        return hal::CONTROL_OK;
    default: return hal::CONTROL_UNSUPPORTED;
    }
}

hal::node_creation_result
test_factory::create_node(hal::HW_TYPE hw_type, hal::node_id id)
{
    if (id != hal::kDefaultNodeId) { return {hal::CONTROL_UNSUPPORTED, nullptr}; }
    switch (hw_type) {
    case hal::HW_TYPE_SENSOR:
        SV_LOG_DEBUG("adaptor.test", "Creating a test sensor.");
        return {hal::CONTROL_OK, std::make_shared<test_sensor>()};
    case hal::HW_TYPE_ISP:
        SV_LOG_DEBUG("adaptor.test", "Creating a test ISP.");
        return {hal::CONTROL_OK, std::make_shared<test_isp>()};
    case hal::HW_TYPE_SCL:
        SV_LOG_DEBUG("adaptor.test", "Creating a test SCL.");
        return {hal::CONTROL_OK, std::make_shared<test_scl>()};
    case hal::HW_TYPE_FRAME_SINK:
        SV_LOG_DEBUG("adaptor.test", "Creating a test frame sink.");
        return {hal::CONTROL_OK, std::make_shared<test_frame_sink>()};
    default:
        return {hal::CONTROL_UNSUPPORTED, nullptr};
    }
}

}

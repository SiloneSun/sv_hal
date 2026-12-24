#ifndef HAL_VIDEO_RESOURCES_H
#define HAL_VIDEO_RESOURCES_H
#include "hal_pipeline.h"
#include "hal_node_factory.h"
#include "hal_sensor_mode_selection.h"
#include "utils/logging.h"
namespace hal {
// 同步创建工具，由pipeline资源事务调用；不决定业务优先级，不保存service回调。
inline node_creation_result create_video_sensor(node_factory& factory, node_id id, const sensor_mode& target)
{
    auto created = factory.create_hal_adaptor(HW_TYPE_SENSOR, id);
    if (created.status != CONTROL_OK) { return created; }
    const auto sensor = std::dynamic_pointer_cast<hal_sensor>(created.value);
    if (!sensor) { return {CONTROL_UNSUPPORTED, nullptr}; }
    std::vector<sensor_mode> modes;
    auto status = sensor->get_supported_modes(modes);
    sensor_mode selected;
    if (status == CONTROL_OK) { status = select_sensor_mode(modes, target, selected); }
    if (status == CONTROL_OK) { status = sensor->set_mode(selected); }
    if (status != CONTROL_OK) { return {status, nullptr}; }
    SV_LOG_INFO("pipeline", "Video Sensor mode selected %ux%u fps=%u/%u",
        selected.width, selected.height, selected.fps_num, selected.fps_den);
    return created;
}
inline std::int8_t acquire_video_source(pipeline::resource_request& resources, pipeline& graph,
    node_factory& factory, node_id id, const sensor_mode& target, sensor_mode& actual)
{
    const auto status = resources.acquire_node(HW_TYPE_SENSOR, id,
        [&factory, id, target] { return create_video_sensor(factory, id, target); });
    if (status != CONTROL_OK) { return status; }
    const auto sensor = std::dynamic_pointer_cast<hal_sensor>(graph.get_node(HW_TYPE_SENSOR, id));
    if (!sensor) { return CONTROL_UNSUPPORTED; }
    const auto query = sensor->get_mode(actual);
    if (query != CONTROL_OK) { return static_cast<std::int8_t>(query); }
    return sensor_mode_covers(actual, target) ? CONTROL_OK : CONTROL_UNSUPPORTED;
}
inline std::int8_t acquire_video_node(pipeline::resource_request& resources, node_factory& factory,
    HW_TYPE type, node_id id)
{
    return resources.acquire_node(type, id, [&factory, type, id] { return factory.create_hal_adaptor(type, id); });
}
}
#endif

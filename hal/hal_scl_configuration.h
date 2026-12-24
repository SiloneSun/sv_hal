#ifndef HAL_SCL_CONFIGURATION_H
#define HAL_SCL_CONFIGURATION_H
#include "hal_pipeline.h"
#include "hal_scl.h"
#include "hal_sensor.h"
#include "hal_venc.h"
#include "utils/logging.h"
namespace hal {
// 共用配置key和恢复逻辑，避免重配替换cleanup后使用不同基线。
inline std::string scl_output_config_key(hal::node_id id, std::uint32_t port)
{
    // 申请和后续重配使用同一规则，避免各处重复拼写实例和端口号。
    return hal::make_node_name(hal::HW_TYPE_SCL, id) + ".output_" + std::to_string(port);
}

inline std::int8_t restore_scl_output(hal::pipeline& pipeline, const std::shared_ptr<hal::hal_scl>& scl,
                                       hal::node_id id, std::uint32_t port, const hal::scl_output_config& config)
{
    hal::scl_output_capabilities capabilities;
    const auto query = scl->get_output_capabilities(port, capabilities);
    if (query != 0) { return static_cast<std::int8_t>(query); }
    // 未配置输出可能继承超出本口能力的上游尺寸（例如 1080p 口继承 4K）。
    // 最后一个使用者释放后将 deinit 节点，无须重新写入这种无效默认尺寸。
    const bool invalid_size = !capabilities.width_alignment || !capabilities.height_alignment ||
        config.width < capabilities.min_width || config.width > capabilities.max_width ||
        config.height < capabilities.min_height || config.height > capabilities.max_height ||
        config.width % capabilities.width_alignment || config.height % capabilities.height_alignment;
    if (invalid_size) {
        return pipeline.node_reference_count(hal::make_node_name(hal::HW_TYPE_SCL, id)) == 1 ?
            hal::CONTROL_OK : hal::CONTROL_UNSUPPORTED;
    }
    const auto status = scl->set_output_config(port, config);
    if (status != 0) { SV_LOG_ERROR("pipeline", "Pipeline: restore SCL output[%u] failed, status=%d", port, status); }
    return static_cast<std::int8_t>(status);
}

inline std::int8_t apply_scl_output(const std::shared_ptr<hal::hal_scl>& scl,
                                     std::uint32_t port, const hal::scl_output_config& config)
{
    auto status = scl->set_output_config(port, config);
    if (status != 0) { return static_cast<std::int8_t>(status); }
    hal::media_info info;
    status = scl->get_outport(port)->get_media_info(info);
    if (status != 0) { return static_cast<std::int8_t>(status); }
    return info.width == config.width && info.height == config.height ?
        hal::CONTROL_OK : hal::CONTROL_INVALID_STATE;
}
// 编码输出严格保持实际输入和目标Sensor的比例；不交换宽高或静默裁切。
inline std::int8_t apply_video_encoding_output(const std::shared_ptr<hal_scl>& scl,
    std::uint32_t input_port, std::uint32_t output_port, const sensor_mode& source, const venc_config& config)
{
    const auto input = scl->get_inport(input_port);
    if (!input) { return hal::CONTROL_INVALID_STATE; }
    hal::media_info actual;
    const auto status = input->get_media_info(actual);
    if (status != hal::CONTROL_OK) { return static_cast<std::int8_t>(status); }
    if (!actual.width || !actual.height || !actual.fps_num || !actual.fps_den ||
        std::uint64_t(actual.width) * source.height != std::uint64_t(actual.height) * source.width ||
        std::uint64_t(actual.width) * config.height != std::uint64_t(actual.height) * config.width ||
        std::uint64_t(actual.fps_num) * config.fps_den < std::uint64_t(config.fps_num) * actual.fps_den) {
        return hal::CONTROL_UNSUPPORTED;
    }
    return apply_scl_output(scl, output_port, {true, {}, config.width, config.height});
}
inline std::int8_t configure_video_scl_output(pipeline::resource_request& resources, pipeline& graph,
    const std::shared_ptr<hal_scl>& scl, node_id id, std::uint32_t port,
    const scl_output_config& config, scl_output_config& baseline)
{
    if (!scl || !scl->get_outport(port)) { return CONTROL_UNSUPPORTED; }
    scl_output_capabilities caps;
    auto status = scl->get_output_capabilities(port, caps);
    if (status != CONTROL_OK) { return static_cast<std::int8_t>(status); }
    if (!caps.width_alignment || !caps.height_alignment ||
        config.width < caps.min_width || config.width > caps.max_width ||
        config.height < caps.min_height || config.height > caps.max_height ||
        config.width % caps.width_alignment || config.height % caps.height_alignment ||
        (!config.use_full_input && !caps.supports_crop)) { return CONTROL_UNSUPPORTED; }
    status = scl->get_output_config(port, baseline);
    if (status != CONTROL_OK) { return static_cast<std::int8_t>(status); }
    return resources.configure(scl_output_config_key(id, port),
        [scl, port, config] { return apply_scl_output(scl, port, config); },
        [owner = &graph, scl, id, port, baseline] { return restore_scl_output(*owner, scl, id, port, baseline); });
}

}
#endif

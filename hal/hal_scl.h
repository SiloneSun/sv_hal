#ifndef HAL_SCL_H
#define HAL_SCL_H

#include "hal_base_node.h"

namespace hal {

struct crop_rect {
    std::uint32_t x = 0;
    std::uint32_t y = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

struct scl_output_config {
    // true 表示完整输入图像，此时忽略 crop；false 时 crop 宽高须非零。
    bool use_full_input = true;
    crop_rect crop;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

// 输出口能力描述；是尺寸范围而非每一种组合均可用的保证。
// 缩放倍率、输入格式等组合限制仍须由 set_output_config 校验。
struct scl_output_capabilities {
    std::uint32_t min_width = 0;
    std::uint32_t max_width = 0;
    std::uint32_t min_height = 0;
    std::uint32_t max_height = 0;
    // 输出宽高必须为对应值的倍数；有效能力的对齐值至少为 1。
    std::uint32_t width_alignment = 0;
    std::uint32_t height_alignment = 0;
    bool supports_crop = false;
    // supports_crop=true 时有效；false 表示裁切可能是多口共享资源。
    bool independent_crop = false;
};

// 缩放能力抽象。端口数量由具体 adaptor 根据底层能力确定。
class hal_scl : public node {
public:
    ~hal_scl() override = default;

    // 上游已连接、节点初始化且未运行时可查询；平台可支持更早查询。
    // port 是逻辑输出口编号。成功替换输出，失败不得修改输出。
    virtual std::int32_t get_output_capabilities(
        std::uint32_t port, scl_output_capabilities& capabilities) const = 0;
    virtual std::int32_t get_output_config(
        std::uint32_t port, scl_output_config& config) const = 0;
    // 首版在已初始化、上游已连接、未运行且该输出口未接下游时设置。
    // crop 坐标基于 SCL 输入，先裁切再缩放；有效范围及对齐由实现校验。
    // 不支持的参数不静默修正，失败保持原配置；成功后媒体信息须同步。
    // 共享裁切若会改变其他已连接输出口，不允许擅自覆盖，应返回状态错误。
    virtual std::int32_t set_output_config(
        std::uint32_t port, const scl_output_config& config) = 0;

protected:
    hal_scl(std::uint32_t inputs, std::uint32_t outputs) : node(inputs, outputs) {}
};

}
#endif

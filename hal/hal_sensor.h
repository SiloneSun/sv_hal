#ifndef HAL_SENSOR_H
#define HAL_SENSOR_H

#include "hal_base_node.h"
#include <vector>

namespace hal {

// Sensor 对外可选规格，不暴露平台模式编号。
// 同规格存在位深/HDR 等变体时，首版由 adaptor 选择默认变体。
struct sensor_mode {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t fps_num = 0;
    std::uint32_t fps_den = 0;
};

class hal_sensor : public node {
public:
    ~hal_sensor() override = default;

    // 创建后、init 前即可查询；adaptor 处理底层查询所需准备工作。
    // 成功时替换 modes，不追加；失败不修改输出。每项为完整可选规格，
    // 不将宽高与帧率分别枚举后任意组合。有效规格的宽高和帧率分子/分母均非零。
    virtual std::int32_t get_supported_modes(std::vector<sensor_mode>& modes) const = 0;
    // 首版仅 init 前可设置。精确选择支持的规格，不自动选择最接近项；
    // 最接近目标的策略属于 app。无效参数返回 INVALID_ARGUMENT，
    // 不支持规格返回 UNSUPPORTED，生命周期不允许时返回 INVALID_STATE。
    // 失败保留之前选择；有理数帧率按数值比较，而非只比较分子分母字面值。
    virtual std::int32_t set_mode(const sensor_mode& mode) = 0;
    // 返回当前选定规格，创建后即可查询平台默认选择；失败不修改输出。
    // 初始化后实际数据规格仍通过输出 port 的 get_media_info 查询。
    virtual std::int32_t get_mode(sensor_mode& mode) const = 0;

    // 通用能力使用正式接口。单位：微秒；失败时不修改调用方输出。
    // 这里演示手动曝光时间，不代表完整的自动曝光（AE）算法配置。
    virtual std::int32_t set_exposure(std::uint32_t exposure_us) = 0;
    virtual std::int32_t get_exposure(std::uint32_t& exposure_us) = 0;

protected:
    // 端口数量由具体 adaptor 根据底层能力确定。
    hal_sensor(std::uint32_t inputs, std::uint32_t outputs) : node(inputs, outputs) {}
};

}
#endif

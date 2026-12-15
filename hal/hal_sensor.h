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
    // init 前选择待用模式；init 后已停止时允许请求重配置，不要求销毁 HAL 对象。
    // 首版运行中拒绝设置。调用方先协调所有受影响功能停止、处理旧连接及
    // 下游配置；仅本 Sensor 已停止不代表公共链路可以被安全修改。
    // adaptor 负责重配本模块及必要的内部 BSP 资源，不替 App 修改 ISP/SCL。
    // 平台暂不支持已初始化重配时明确返回 UNSUPPORTED；尚有旧连接、内部
    // 清理未完成等状态不允许重配时返回 INVALID_STATE，不静默拆除连接。
    // 成功后 get_mode 和本节点端口 media_info 须反映新规格，保持已停止，
    // 不因设置而向业务下游送帧；下游规格及重新绑定由调用方另行协调。
    // 精确选择支持的规格，不自动选择最接近项；选择策略属于 App。
    // 无效参数返回 INVALID_ARGUMENT，不支持规格返回 UNSUPPORTED。
    // 失败应保留/恢复旧模式；若底层已部分改变且恢复失败，必须报错，
    // 禁止仅回写缓存假装恢复。此时模式/媒体查询和 start 须报状态错误，
    // 直到显式恢复或完成 deinit/init；调用方不能凭缓存继续使用旧链路。
    // 有理数帧率按数值比较，而非只比较分子分母字面值。
    virtual std::int32_t set_mode(const sensor_mode& mode) = 0;
    // 返回当前选定规格，创建后即可查询平台默认选择；失败不修改输出。
    // 硬件模式在重配失败后无法确认时返回错误，不输出陈旧选择。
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

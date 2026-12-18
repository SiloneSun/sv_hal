#ifndef HAL_ISP_H
#define HAL_ISP_H

#include "hal_base_node.h"

namespace hal {

// 曝光时间统一使用微秒；不向App泄漏UVC的100us单位或SDK类型。
struct exposure_status {
    bool automatic{true};
    std::uint32_t time_us{0}, minimum_us{0}, maximum_us{0};
};
// ISP 能力抽象。端口数量由具体 adaptor 根据底层能力确定。
class hal_isp : public node {
public:
    ~hal_isp() override = default;
    virtual int query_exposure(exposure_status&) const { return CONTROL_UNSUPPORTED; }
    virtual int set_auto_exposure(bool) { return CONTROL_UNSUPPORTED; }
    virtual int set_exposure_time(std::uint32_t) { return CONTROL_UNSUPPORTED; }

protected:
    hal_isp(std::uint32_t inputs, std::uint32_t outputs) : node(inputs, outputs) {}
};

}
#endif

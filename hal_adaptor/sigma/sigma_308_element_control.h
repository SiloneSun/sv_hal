#ifndef SIGMA_308_ELEMENT_CONTROL_H
#define SIGMA_308_ELEMENT_CONTROL_H

#include <memory>

namespace sv {
class sv_element;
}

namespace hal_adaptor {

class sigma_308_element_control {
public:
    sigma_308_element_control();
    ~sigma_308_element_control();
    sigma_308_element_control(const sigma_308_element_control&) = delete;
    sigma_308_element_control& operator=(const sigma_308_element_control&) = delete;
    void start_one(const std::shared_ptr<sv::sv_element>& element);
    void stop_one(const std::shared_ptr<sv::sv_element>& element);
};

// 内部兼容工具：只启停传入节点，不遍历连接，不管理节点生命周期。
// 兼容现有void调用方：element返回失败时记录日志，不承诺所有SDK硬件错误均能透传。
void sigma_308_start_element(const std::shared_ptr<sv::sv_element>& element);
void sigma_308_stop_element(const std::shared_ptr<sv::sv_element>& element);

}
#endif

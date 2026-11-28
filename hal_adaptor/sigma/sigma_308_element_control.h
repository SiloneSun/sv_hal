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
private:
    class implementation;
    std::unique_ptr<implementation> m_impl;
};

// 内部兼容工具：只启停传入节点，不遍历连接，不管理节点生命周期。
// sv_graph 的原有辅助方法不提供返回值，因此这里也不声明可检测硬件失败。
void sigma_308_start_element(const std::shared_ptr<sv::sv_element>& element);
void sigma_308_stop_element(const std::shared_ptr<sv::sv_element>& element);

}
#endif

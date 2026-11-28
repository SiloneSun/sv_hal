#include "sigma_308_element_control.h"
#include "sv_graph.h"

namespace hal_adaptor {

// 借用 sv_graph 已有的访问权限；不向基类登记任何 element。
// 基类析构时节点集合为空，不会重复启停或拆除 HAL 管理的链路。
class sigma_308_element_control::implementation final : private sv::sv_graph {
public:
    implementation() : sv_graph("") {}

    void start_one(const std::shared_ptr<sv::sv_element>& element)
    {
        start_inner(element);
        return;
    }

    void stop_one(const std::shared_ptr<sv::sv_element>& element)
    {
        stop_inner(element);
        return;
    }
};

sigma_308_element_control::sigma_308_element_control()
    : m_impl(std::make_unique<implementation>()) {}

sigma_308_element_control::~sigma_308_element_control() = default;

void sigma_308_element_control::start_one(const std::shared_ptr<sv::sv_element>& element)
{
    if (element) { m_impl->start_one(element); }
    return;
}

void sigma_308_element_control::stop_one(const std::shared_ptr<sv::sv_element>& element)
{
    if (element) { m_impl->stop_one(element); }
    return;
}

namespace {
sigma_308_element_control& controller()
{
    static sigma_308_element_control instance;
    return instance;
}

}

void sigma_308_start_element(const std::shared_ptr<sv::sv_element>& element)
{
    if (element) {
        controller().start_one(element);
    }
    return;
}

void sigma_308_stop_element(const std::shared_ptr<sv::sv_element>& element)
{
    if (element) {
        controller().stop_one(element);
    }
    return;
}

}

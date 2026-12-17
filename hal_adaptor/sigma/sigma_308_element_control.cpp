#include "sigma_308_element_control.h"
#include "sv_element.h"
#include "bsp/308g/element_lifecycle_access.h"
#include "utils/logging.h"

namespace hal_adaptor {

// HAL管理拓扑及业务运行申请，本地控制桥只调用当前element，不能借用
// sv_graph::start_inner：公共库该函数会递归启动所有已连接下游。
using lifecycle_access = bsp_308g::detail::element_lifecycle_access<sv::sv_element>;

sigma_308_element_control::sigma_308_element_control() = default;
sigma_308_element_control::~sigma_308_element_control() = default;

void sigma_308_element_control::start_one(const std::shared_ptr<sv::sv_element>& element)
{
    if (element && !lifecycle_access::start_one(*element)) {
        SV_LOG_ERROR("adaptor.element", "308G single element start failed: name=%s", element->get_name().c_str());
    }
    return;
}

void sigma_308_element_control::stop_one(const std::shared_ptr<sv::sv_element>& element)
{
    if (element && !lifecycle_access::stop_one(*element)) {
        SV_LOG_ERROR("adaptor.element", "308G single element stop failed: name=%s", element->get_name().c_str());
    }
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

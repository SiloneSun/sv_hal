#include "scl_instance.h"
#include <mutex>
#include <utility>

namespace bsp_308g {
namespace {
std::mutex resource_mutex;
// 弱引用不拥有 channel；若内部端点暂时仍持有 element，也不得提前重新申请。
std::weak_ptr<sv::sv_scl> realtime_element;
std::weak_ptr<sv::sv_scl> rdma_element;
std::once_flag layout_initialized;

void configure_layout()
{
    // 进程内固定布局，首次创建前设置，此后禁止切换。
    sv::sv_scl::g_hwscl[sv::sv_scl::type_isp_realtime0] = E_MI_SCL_HWSCL1 | E_MI_SCL_HWSCL2;
    sv::sv_scl::g_hwscl[sv::sv_scl::type_dma0] = E_MI_SCL_HWSCL0;
    return;
}
}

bool scl_instance::acquire(scl_instance_id id, std::shared_ptr<scl_instance>& result,
                           bool& occupied)
{
    if (id != scl_instance_id::realtime && id != scl_instance_id::rdma) { return false; }
    // 局部对象的析构发生在锁释放后，包括 BSP 创建抛出异常时。
    auto instance = std::shared_ptr<scl_instance>(new scl_instance(id));
    occupied = false;
    {
        std::lock_guard<std::mutex> lock(resource_mutex);
        auto& active = id == scl_instance_id::realtime ? realtime_element : rdma_element;
        if (!active.expired()) { occupied = true; return false; }
        std::call_once(layout_initialized, configure_layout);
        const auto type = id == scl_instance_id::realtime ?
            sv::sv_scl::type_isp_realtime0 : sv::sv_scl::type_dma0;
        const auto name = id == scl_instance_id::realtime ? "hal308_scl_0" : "hal308_scl_1";
        instance->m_element = sv::sv_scl::get_instance(name, type);
        if (!instance->m_element) { return false; }
        active = instance->m_element;
    }
    result = std::move(instance);
    return true;
}

scl_instance::~scl_instance()
{
    std::lock_guard<std::mutex> lock(resource_mutex);
    if (m_element) {
        // 通常在这里销毁 channel；其他端点尚有引用时，弱引用仍阻止再次申请。
        m_element.reset();
    }
}
}

#ifndef BSP_308G_SCL_INSTANCE_H
#define BSP_308G_SCL_INSTANCE_H

#include "sv_scl.h"
#include <cstdint>
#include <memory>

namespace bsp_308g {

// 进程内两种 SCL 资源布局。编号属于 BSP，不由 HAL 直接解释。
enum class scl_instance_id { realtime, rdma };

// 持有一个 channel 及对应逻辑实例的独占使用权。
// device 创建/销毁和 channel 编号分配仍由 sv_element 管理。
class scl_instance {
public:
    static bool acquire(scl_instance_id id, std::shared_ptr<scl_instance>& result,
                        bool& occupied);
    ~scl_instance();
    scl_instance(const scl_instance&) = delete;
    scl_instance& operator=(const scl_instance&) = delete;
    const std::shared_ptr<sv::sv_scl>& element() const { return m_element; }
private:
    explicit scl_instance(scl_instance_id id) : m_id(id) {}
    scl_instance_id m_id;
    std::shared_ptr<sv::sv_scl> m_element;
};
}
#endif

#ifndef BSP_308G_ENDPOINT_H
#define BSP_308G_ENDPOINT_H

#include <cstdint>
#include <memory>
#include "sv_element.h"

namespace bsp_308g {

// 描述某个输入口接受数据的方式；两个能力可以同时存在。
// 这里只声明能力，实际绑定仍调用 sv_element 的接口。
struct input_endpoint {
    std::shared_ptr<sv::sv_element> element;
    std::uint32_t port = 0;
    bool hardware_binding = false;
    bool software_callback = false;
    // 仅 hardware_binding 为 true 时有效，由接收端给出要求。
    MI_SYS_BindType_e bind_type = E_MI_SYS_BIND_TYPE_FRAME_BASE;
};

}
#endif

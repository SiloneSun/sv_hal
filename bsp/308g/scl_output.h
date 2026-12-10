#ifndef BSP_308G_SCL_OUTPUT_H
#define BSP_308G_SCL_OUTPUT_H

#include "sv_scl.h"

namespace bsp_308g {

// 只配置未连接且未使能的输出口，不改公共输入裁切；零 crop 表示完整输入。
// 与 sv_element 一致：绑定使能输出时才将配置应用到硬件。
// align_32 由 adaptor 决定，控制缓冲布局，不改变有效图像宽高。
bool configure_scl_output(const std::shared_ptr<sv::sv_scl>& scl, unsigned port,
                          unsigned width, unsigned height, sv::SV_RECT crop, bool align_32);

}
#endif

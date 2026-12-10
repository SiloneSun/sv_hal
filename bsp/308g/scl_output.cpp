#include "scl_output.h"

namespace bsp_308g {

bool configure_scl_output(const std::shared_ptr<sv::sv_scl>& scl, unsigned port,
                          unsigned width, unsigned height, sv::SV_RECT crop, bool align_32)
{
    const auto output = scl ? scl->get_outport(port) : nullptr;
    // 只配置未连接、未使能的输出口；失败绑定留下的使能状态须先清理。
    // 不调用受保护的 enable_port，也不绕过端口状态直接操作硬件。
    if (!output || output->is_connected() || output->get_enable()) { return false; }
    // 先执行可能分配内存的操作，再修改不分配内存的裁切缓存。
    sv::sv_mediainfo media{};
    media.v.rc.w = width;
    media.v.rc.h = height;
    if (!output->set_mediainfo(media)) { return false; }
    if (!output->set_crop(crop)) { return false; }
    output->set_align_32(align_32);
    return true;
}

}

#ifndef TEST_ADAPTOR_ENDPOINT_H
#define TEST_ADAPTOR_ENDPOINT_H
#include "bsp/test/node.h"
#include "hal/hal_media_info.h"
#include "hal/hal_status.h"

/*
    test_endpoint 是 test adaptor 之间取得对方 BSP 节点的统一接口，用于完成底层绑定。
    例如 HAL 要连接 ISP 和 SCL，传给 test_isp::connect_next() 的下游类型只是 hal::node&。
    但 BSP 的绑定需要的是 test_bsp::node，因此需要一次转换：

        auto* endpoint = dynamic_cast<test_endpoint*>(&next);
        if (!endpoint) {
            return hal::CONTROL_UNSUPPORTED;
        }
        return m_bsp->connect_next(endpoint->bsp_node());

    这段代码的含义是：
    1. 检查下游是否属于兼容的 test adaptor。
    2. 通过 bsp_node() 取得下游持有的 BSP 节点。
    3. 将两个 BSP 节点绑定起来。
    没有这个接口，ISP adaptor 就得逐个识别 test_scl、test_frame_sink 等具体类；以后每增加一种下游，都可能要修改绑定代码。
    它只存在于 test adaptor 内部，HAL 和 App 不需要知道它。其他平台可以使用自己的衔接方式，不必实现 test_endpoint。

*/
namespace hal_adaptor {
class test_endpoint {
public:
    virtual ~test_endpoint() = default;
    virtual std::shared_ptr<test_bsp::node> bsp_node() const = 0;
protected:
    // 共用转换逻辑；两层类型保持独立，只有 adaptor 理解两者。
    std::int32_t query_media_info(bool output, std::uint32_t index, hal::media_info& info) const
    {
        const auto bsp=bsp_node();
        if (!bsp) { return hal::CONTROL_INVALID_STATE; }
        test_bsp::media_info result;
        const auto status=output ? bsp->get_output_media_info(index,result)
                                 : bsp->get_input_media_info(index,result);
        if (status!=0) { return status; }
        if (result.format!=test_bsp::pixel_format::I420) { return hal::CONTROL_UNSUPPORTED; }
        info={result.width,result.height,hal::pixel_format::I420,result.fps_num,result.fps_den};
        return hal::CONTROL_OK;
    }
};
}
#endif

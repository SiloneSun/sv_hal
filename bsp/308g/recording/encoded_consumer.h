#ifndef BSP_308G_ENCODED_CONSUMER_H
#define BSP_308G_ENCODED_CONSUMER_H
#include <cstddef>
#include <cstdint>
namespace bsp_308g {
// 只在原VENC取帧线程内借用；消费者必须短时复制到有界队列，不保存SDK裸指针。
class encoded_consumer {
public:
    virtual ~encoded_consumer() = default;
    virtual void receive_video(const std::uint8_t*, std::size_t, std::uint64_t pts_us) = 0;
};
}
#endif

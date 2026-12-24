#ifndef BSP_308G_PCM_CONSUMER_H
#define BSP_308G_PCM_CONSUMER_H
#include <cstddef>
#include <cstdint>
namespace bsp_308g {
// 同步借用本帧；返回后不得保存data。消费者自行复制到有界队列，不阻塞采集。
class pcm_consumer {
public:
    virtual ~pcm_consumer() = default;
    virtual void receive_pcm(const std::uint8_t* data, std::size_t bytes) = 0;
    virtual void receive_pcm_at(const std::uint8_t* data, std::size_t bytes, std::uint64_t)
    { receive_pcm(data, bytes); return; }
    virtual std::uint32_t pcm_input_port() const { return 0; }
};
}
#endif

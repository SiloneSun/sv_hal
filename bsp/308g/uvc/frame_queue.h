#ifndef BSP_308G_UVC_FRAME_QUEUE_H
#define BSP_308G_UVC_FRAME_QUEUE_H
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
namespace bsp_308g {
// 数据视图与持有者一起排队，不复制每张编码帧，也不保留无主裸指针。
struct uvc_packet {
    std::shared_ptr<const void> owner;
    const std::uint8_t* data = nullptr;
    std::size_t size = 0;
    bool keyframe = false;
};
class uvc_frame_queue {
public:
    void start(bool h264);
    void stop();
    bool push(uvc_packet packet);
    bool copy_to(void* destination, std::size_t capacity, std::size_t& length, bool& keyframe);
    bool take_idr_request();
private:
    static constexpr std::size_t kMaxFrames = 4;
    static constexpr std::size_t kMaxBytes = 12 * 1024 * 1024;
    std::mutex mutex;
    std::deque<uvc_packet> packets;
    std::size_t bytes = 0;
    bool active = false, h264 = false, waiting_idr = true, idr_requested = false;
};
}
#endif

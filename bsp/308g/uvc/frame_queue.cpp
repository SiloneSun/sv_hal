#include "frame_queue.h"
#include <cstring>
namespace bsp_308g {
namespace {
unsigned nal_flags(const std::uint8_t* data, std::size_t size)
{
    unsigned flags = 0;
    // 完整access unit中的Annex-B起始码，可跨sv_venc原始包边界；
    // sv_venc在交付前已将同一帧的编码包拼成连续缓冲。
    for (std::size_t i = 0; i + 3 < size; ++i) {
        if (data[i] || data[i+1]) { continue; }
        std::size_t header = i + 2;
        if (data[header] == 0 && header + 1 < size) { ++header; }
        if (data[header] != 1 || header + 1 >= size) { continue; }
        switch (data[header+1] & 31) {
        case 5: flags |= 1; break;
        case 7: flags |= 2; break;
        case 8: flags |= 4; break;
        default: break;
        }
    }
    return flags;
}
}
void uvc_frame_queue::start(bool codec)
{
    std::lock_guard<std::mutex> lock(mutex);
    packets.clear(); bytes = 0; active = true; h264 = codec;
    waiting_idr = codec; idr_requested = codec;
    return;
}
void uvc_frame_queue::stop()
{
    std::lock_guard<std::mutex> lock(mutex);
    active = false; packets.clear(); bytes = 0; idr_requested = false;
    return;
}
bool uvc_frame_queue::push(uvc_packet packet)
{
    if (!packet.owner || !packet.data || !packet.size) { return false; }
    std::lock_guard<std::mutex> lock(mutex);
    if (!active) { return false; }
    if (packet.size > kMaxBytes) {
        packets.clear(); bytes = 0;
        if (h264) { waiting_idr = true; idr_requested = true; }
        return false;
    }
    if (packets.size() == kMaxFrames || bytes > kMaxBytes - packet.size) {
        packets.clear(); bytes = 0;
        if (h264) { waiting_idr = true; idr_requested = true; }
    }
    if (h264) {
        const auto flags = nal_flags(packet.data, packet.size);
        packet.keyframe = (flags & 1) != 0;
        // 溢出后只从同一access unit内包含SPS/PPS的IDR恢复，绝不输出缺参考P帧。
        if (waiting_idr && flags != 7) { return false; }
        waiting_idr = false;
    } else { packet.keyframe = true; }
    packets.push_back(std::move(packet)); bytes += packets.back().size;
    return true;
}
bool uvc_frame_queue::copy_to(void* destination, std::size_t capacity, std::size_t& length, bool& keyframe)
{
    std::lock_guard<std::mutex> lock(mutex);
    length = 0; keyframe = false;
    if (!active || !destination || packets.empty()) { return false; }
    const auto& packet = packets.front();
    if (packet.size > capacity) {
        packets.clear(); bytes = 0;
        if (h264) { waiting_idr = true; idr_requested = true; }
        return false;
    }
    std::memcpy(destination, packet.data, packet.size);
    length = packet.size; keyframe = packet.keyframe;
    bytes -= packet.size; packets.pop_front();
    return true;
}
bool uvc_frame_queue::take_idr_request()
{
    std::lock_guard<std::mutex> lock(mutex);
    const bool result = idr_requested; idr_requested = false;
    return result;
}
}

#include "bsp/308g/uvc/frame_queue.h"
#include <array>
#include <cstdlib>
#include <vector>
namespace {
void check(bool result) { if (!result) { std::abort(); } return; }
bsp_308g::uvc_packet packet(std::initializer_list<std::uint8_t> bytes)
{
    auto owner = std::make_shared<std::vector<std::uint8_t>>(bytes);
    return {owner, owner->data(), owner->size(), false};
}
}
int main()
{
    bsp_308g::uvc_frame_queue queue;
    std::array<std::uint8_t, 128> output{};
    std::size_t length = 99; bool key = false;
    queue.start(true);
    const auto predicted = packet({0, 0, 1, 0x41, 0x55});
    const auto standalone_idr = packet({0, 0, 1, 0x65, 0x55});
    const auto sync = packet({0, 0, 0, 1, 0x67, 0x11, 0, 0, 1, 0x68, 0x22, 0, 0, 1, 0x65, 0x33});
    check(!queue.push(predicted) && !queue.push(standalone_idr));
    check(queue.push(sync) && queue.push(predicted));
    check(queue.copy_to(output.data(), output.size(), length, key) && key && length == sync.size);
    check(queue.copy_to(output.data(), output.size(), length, key) && !key);
    for (unsigned i = 0; i < 4; ++i) { check(queue.push(predicted)); }
    check(!queue.push(predicted)); // 溢出不能继续交付缺参考帧的序列。
    check(!queue.copy_to(output.data(), output.size(), length, key));
    check(queue.take_idr_request() && queue.push(sync));
    check(!queue.copy_to(output.data(), 2, length, key) && length == 0);
    check(!queue.push(predicted) && queue.push(sync));
    queue.stop();
    check(!queue.push(sync) && !queue.copy_to(output.data(), output.size(), length, key));
    queue.start(false);
    for (unsigned i = 0; i < 6; ++i) { check(queue.push(predicted)); }
    check(queue.copy_to(output.data(), output.size(), length, key) && key);
    queue.stop();
    return 0;
}

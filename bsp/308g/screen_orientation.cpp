#include "screen_orientation.h"
#include <cerrno>
#include <cctype>
#include <cstddef>
#include <fcntl.h>
#include <mutex>
#include <optional>
#include <unistd.h>

namespace bsp_308g {
namespace {

std::mutex orientation_mutex;
bool test_enabled = false;
std::optional<screen_orientation> test_orientation;

// 驱动正常输出仅一个状态字符和换行；限制异常内容的读取长度。
constexpr std::size_t kMaxStateTextLength = 32;
constexpr char kPortraitState = '0';
constexpr char kLandscapeState = '1';

bool parse_orientation(const char* text, std::size_t length, screen_orientation& orientation)
{
    std::size_t begin = 0;
    while (begin < length && std::isspace(static_cast<unsigned char>(text[begin]))) { ++begin; }
    while (length > begin && std::isspace(static_cast<unsigned char>(text[length - 1]))) { --length; }
    if (length - begin != 1) { return false; }
    if (text[begin] == kPortraitState) { orientation = screen_orientation::portrait; }
    else if (text[begin] == kLandscapeState) { orientation = screen_orientation::landscape; }
    else { return false; }
    return true;
}

}

void set_screen_orientation_test(bool enabled)
{
    std::lock_guard<std::mutex> lock(orientation_mutex);
    if (!enabled || !test_enabled) { test_orientation.reset(); }
    test_enabled = enabled;
    return;
}
bool set_test_screen_orientation(screen_orientation orientation)
{
    if (orientation != screen_orientation::portrait && orientation != screen_orientation::landscape) { return false; }
    std::lock_guard<std::mutex> lock(orientation_mutex);
    if (!test_enabled) { return false; }
    test_orientation = orientation;
    return true;
}

orientation_query_result query_screen_orientation(screen_orientation& orientation, const char* path)
{
    {
        std::lock_guard<std::mutex> lock(orientation_mutex);
        if (test_enabled) {
            if (!test_orientation) { return orientation_query_result::failed; }
            orientation = *test_orientation;
            return orientation_query_result::ok;
        }
    }
    // 真实I/O不持锁；与切换竞争的查询按进入时选择的来源完成，调用者下一次读取会见新状态。
    if (!path || !*path) { return orientation_query_result::failed; }
    int fd;
    do { fd = ::open(path, O_RDONLY | O_CLOEXEC); } while (fd < 0 && errno == EINTR);
    if (fd < 0) {
        return errno == ENOENT || errno == ENOTDIR ? orientation_query_result::unsupported
                                                 : orientation_query_result::failed;
    }

    char text[kMaxStateTextLength];
    std::size_t length = 0;
    bool complete = false;
    while (length < sizeof(text)) {
        const auto count = ::read(fd, text + length, sizeof(text) - length);
        if (count < 0 && errno == EINTR) { continue; }
        if (count < 0) { break; }
        if (count == 0) { complete = true; break; }
        length += static_cast<std::size_t>(count);
    }
    // Linux close 失败后不重试同一个 fd，避免误关闭被其他线程复用的描述符。
    const bool closed = ::close(fd) == 0;
    screen_orientation result;
    if (!complete || !closed || !parse_orientation(text, length, result)) {
        return orientation_query_result::failed;
    }
    orientation = result;
    return orientation_query_result::ok;
}

}

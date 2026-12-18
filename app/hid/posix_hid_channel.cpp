#include "hid_channel.h"
#include "utils/logging.h"
#include <algorithm>
#include <chrono>
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
namespace sx_app::snh {
namespace {
constexpr int kPollSliceMs = 50;
constexpr auto kResponseTimeout = std::chrono::milliseconds(1000);
using clock = std::chrono::steady_clock;
class posix_hid_channel final : public hid_channel {
public:
    ~posix_hid_channel() override { close(); }
    bool open(const std::string& path) override
    {
        close();
        descriptor = ::open(path.c_str(), O_RDWR | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
        if (descriptor < 0) { return false; }
        struct stat info{};
        if (::fstat(descriptor, &info) != 0 || !S_ISCHR(info.st_mode) || ::flock(descriptor, LOCK_EX | LOCK_NB) != 0) { close(); return false; }
        return true;
    }
    read_result receive(wire_report& report, const std::atomic<bool>& stopping) override
    {
        if (stopping.load()) { return read_result::cancelled; }
        if (descriptor < 0) { return read_result::failed; }
        pollfd item{descriptor, POLLIN, 0};
        const int ready = ::poll(&item, 1, kPollSliceMs);
        if (stopping.load()) { return read_result::cancelled; }
        if (ready < 0) { return errno == EINTR ? read_result::idle : read_result::failed; }
        if (item.revents & (POLLERR | POLLHUP | POLLNVAL)) { return read_result::failed; }
        if (!(item.revents & POLLIN)) { return read_result::idle; }
        const auto count = ::read(descriptor, report.data(), report.size());
        if (count < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) { return read_result::idle; }
        // f_hid.c原样交付USB报告，包括ID；短报告不拼接到下一份独立报告。
        if (count != static_cast<ssize_t>(report.size())) {
            if (count > 0) { invalid_length = true; return read_result::idle; }
            return read_result::failed;
        }
        if (invalid_length) { SV_LOG_WARN("hid.io", "short HID report discarded before current report"); invalid_length = false; }
        return read_result::report;
    }
    bool send(const std::vector<wire_report>& reports, const std::atomic<bool>& stopping) override
    {
        if (descriptor < 0) { return false; }
        const auto deadline = clock::now() + kResponseTimeout;
        for (const auto& report : reports) {
            bool written = false;
            while (!stopping.load() && clock::now() < deadline) {
                const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - clock::now()).count();
                pollfd item{descriptor, POLLOUT, 0};
                const int ready = ::poll(&item, 1, static_cast<int>(std::max<long long>(1, std::min<long long>(kPollSliceMs, left))));
                if (stopping.load()) { return false; }
                if (ready < 0 && errno == EINTR) { continue; }
                if (ready < 0 || (item.revents & (POLLERR | POLLHUP | POLLNVAL))) { return false; }
                if (!(item.revents & POLLOUT)) { continue; }
                const auto count = ::write(descriptor, report.data(), report.size());
                if (count < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) { continue; }
                // 一次write是一份报告；短写不能当字节流续写成另一份报告。
                if (count != static_cast<ssize_t>(report.size())) { return false; }
                written = true; break;
            }
            if (!written) { return false; }
        }
        return true;
    }
    void close() override
    {
        if (descriptor >= 0) { ::close(descriptor); descriptor = -1; }
        invalid_length = false; return;
    }
private:
    int descriptor{-1};
    bool invalid_length{false};
};
}
std::unique_ptr<hid_channel> make_posix_hid_channel() { return std::make_unique<posix_hid_channel>(); }
}

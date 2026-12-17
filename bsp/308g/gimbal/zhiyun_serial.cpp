#include "zhiyun_serial.h"
#include "utils/logging.h"
#include <chrono>
#include <cerrno>
#include <algorithm>
#include <fcntl.h>
#include <sys/file.h>
#include <poll.h>
#include <termios.h>
#include <unistd.h>
namespace bsp_308g::zhiyun {
namespace {
using clock = std::chrono::steady_clock;
constexpr std::size_t kCaptureBytes = 64;
// 固定容量，十六进制转换仅在失败返回之后进行，不逐字节打印。
template<std::size_t Size> std::array<char, Size * 3 + 1> hex_bytes(
    const std::array<std::uint8_t, Size>& bytes, std::size_t count)
{
    constexpr char digits[] = "0123456789abcdef";
    std::array<char, Size * 3 + 1> text{};
    for (std::size_t i = 0; i < count && i < Size; ++i) {
        text[i * 3] = digits[bytes[i] >> 4]; text[i * 3 + 1] = digits[bytes[i] & 15];
        text[i * 3 + 2] = ' ';
    }
    return text;
}
constexpr int kIoError = -9, kTimeout = -10;
struct io_diagnostic { int error_number{0}; short poll_events{0}; };
int wait_ready(int fd, short events, clock::time_point deadline, io_diagnostic* diagnostic = nullptr)
{
    while (clock::now() < deadline) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - clock::now()).count();
        pollfd item{fd, events, 0};
        const int result = ::poll(&item, 1, static_cast<int>(std::max<std::int64_t>(1, left)));
        if (result < 0 && errno == EINTR) { continue; }
        if (result < 0) {
            if (diagnostic) { diagnostic->error_number = errno; }
            return kIoError;
        }
        if (item.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            if (diagnostic) { diagnostic->error_number = 0; diagnostic->poll_events = item.revents; }
            return kIoError;
        }
        if (result > 0 && (item.revents & events)) { return 0; }
    }
    return kTimeout;
}
int write_frame(int fd, const frame& bytes, clock::time_point deadline, std::size_t* written = nullptr, io_diagnostic* diagnostic = nullptr)
{
    std::size_t sent = 0;
    if (written) { *written = 0; }
    while (sent < bytes.size()) {
        const int ready = wait_ready(fd, POLLOUT, deadline, diagnostic);
        if (ready) { return ready; }
        const auto count = ::write(fd, bytes.data() + sent, bytes.size() - sent);
        if (count > 0) {
            sent += static_cast<std::size_t>(count);
            if (written) { *written = sent; }
        }
        else if (count < 0 && errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK) {
            if (diagnostic) { diagnostic->error_number = errno; }
            return kIoError;
        }
    }
    return 0;
}
}
serial_port::~serial_port() { close_port(); }
int serial_port::open_port(const std::string& path, unsigned timeout_ms)
{
    if (fd >= 0 || timeout_ms < 10 || timeout_ms > 1000) { return -2; }
    device_path = path;
    fd = ::open(path.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        const int saved_errno = errno;
        SV_LOG_WARN("gimbal.serial", "open_failed path=%s stage=open errno=%d", path.c_str(), saved_errno);
        return kIoError;
    }
    // 协作式独占锁：同进程不同实例也不能重复占用；其他控制程序也须遵守锁约定。
    termios options{};
    if (::flock(fd, LOCK_EX | LOCK_NB) != 0 || ::tcgetattr(fd, &options) != 0) {
        const int saved_errno = errno;
        SV_LOG_WARN("gimbal.serial", "open_failed path=%s stage=lock_or_getattr errno=%d", path.c_str(), saved_errno);
        close_port(); return kIoError;
    }
    ::cfmakeraw(&options);
    options.c_cflag |= CLOCAL | CREAD;
    options.c_cflag &= ~(CSTOPB | PARENB | CRTSCTS);
    options.c_cc[VMIN] = 0; options.c_cc[VTIME] = 0;
    if (::cfsetispeed(&options, B921600) || ::cfsetospeed(&options, B921600) ||
        ::tcsetattr(fd, TCSANOW, &options) || ::tcflush(fd, TCIOFLUSH)) {
        const int saved_errno = errno;
        SV_LOG_WARN("gimbal.serial", "open_failed path=%s stage=configure_or_flush errno=%d", path.c_str(), saved_errno);
        close_port(); return kIoError;
    }
    timeout = timeout_ms; fault = false;
    SV_LOG_INFO("gimbal.serial", "opened path=%s baud=921600 timeout_ms=%u", device_path.c_str(), timeout);
    return 0;
}
void serial_port::close_port()
{
    if (fd >= 0) { ::close(fd); fd = -1; }
    return;
}
int serial_port::transact(std::uint16_t command, std::uint16_t parameter, std::uint16_t& reply)
{
    if (fd < 0 || fault) { return kIoError; }
    const auto begin = clock::now();
    const auto deadline = begin + std::chrono::milliseconds(timeout);
    const auto tx = make_frame(command, parameter);
    std::size_t tx_written = 0, rx_count = 0, captured = 0, rejected = 0;
    std::array<std::uint8_t, kCaptureBytes> rx{};
    frame last_rejected{};
    reply_error last_error = reply_error::none;
    const char* stage = "write";
    io_diagnostic diagnostic;
    int result = write_frame(fd, tx, deadline, &tx_written, &diagnostic);
    frame bytes{};
    std::size_t used = 0;
    while (result == 0) {
        stage = "wait_reply";
        result = wait_ready(fd, POLLIN, deadline, &diagnostic);
        if (result) { break; }
        std::uint8_t byte = 0;
        const auto count = ::read(fd, &byte, 1);
        if (count < 0 && errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK) {
            diagnostic.error_number = errno; stage = "read"; result = kIoError; break;
        }
        if (count != 1) { continue; }
        ++rx_count;
        if (captured < rx.size()) { rx[captured++] = byte; }
        if (used == 0 && byte != 0x24) { continue; }
        if (used == 1 && byte != 0x3e) { used = byte == 0x24 ? 1 : 0; continue; }
        bytes[used++] = byte;
        if (used == bytes.size()) {
            if (parse_reply(bytes, command, reply)) { return 0; }
            ++rejected; last_rejected = bytes; last_error = validate_reply(bytes, command);
            // 有界窗口重新找帧头，CRC/命令不符的帧不完成事务。
            std::move(bytes.begin() + 1, bytes.end(), bytes.begin());
            used = bytes.size() - 1;
            while (used && bytes[0] != 0x24) {
                std::move(bytes.begin() + 1, bytes.begin() + used, bytes.begin()); --used;
            }
        }
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(clock::now() - begin).count();
    // 事务已结束再输出；没有收到数据与收到但拒绝明确区分，捕获有界。
    const auto tx_hex = hex_bytes(tx, tx_written);
    const auto rx_hex = hex_bytes(rx, captured);
    const auto rejected_hex = hex_bytes(last_rejected, rejected ? last_rejected.size() : 0);
    SV_LOG_WARN("gimbal.serial", "transaction_failed path=%s cmd=0x%04x param=0x%04x stage=%s status=%d errno=%d poll_events=0x%x elapsed_ms=%lld timeout_ms=%u tx_written=%zu rx_bytes=%zu rx_captured=%zu rejected=%zu last_reject=%s tx=[%s] rx_first=[%s] last_rejected=[%s]",
        device_path.c_str(), static_cast<unsigned>(command), static_cast<unsigned>(parameter), stage,
        result, diagnostic.error_number, static_cast<unsigned>(diagnostic.poll_events), static_cast<long long>(elapsed), timeout, tx_written, rx_count, captured,
        rejected, reply_error_name(last_error), tx_hex.data(), rx_hex.data(), rejected_hex.data());
    fault = true; // 无事务序号：超时后禁止下一次移动，不能用迟到应答续跑。
    return result;
}
int serial_port::emergency_zero()
{
    if (fd < 0) { return kIoError; }
    const auto deadline = clock::now() + std::chrono::milliseconds(timeout);
    int first_error = 0;
    for (const auto axis : {kYawSpeed, kPitchSpeed, kRollSpeed}) {
        const int result = write_frame(fd, make_frame(axis, 2048), deadline);
        if (!first_error) { first_error = result; }
    }
    return first_error ? first_error : kIoError; // 即使写入成功也没有可信应答。
}
}

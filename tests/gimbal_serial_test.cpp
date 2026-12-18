#include "bsp/308g/gimbal/zhiyun_serial.h"
#include <chrono>
#include <cstdlib>
#include <fcntl.h>
#include <thread>
#include <unistd.h>
namespace {
void check(bool value) { if (!value) { std::abort(); } return; }
}
int main()
{
    using namespace bsp_308g::zhiyun;
    const int master = ::posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
    check(master >= 0 && ::grantpt(master) == 0 && ::unlockpt(master) == 0);
    const char* slave = ::ptsname(master); check(slave);
    serial_port port;
    check(port.open_port(slave, 100) == 0);
    serial_port duplicate; check(duplicate.open_port(slave, 100) != 0);
    auto responder = std::thread([master] {
        frame request{}; std::size_t used = 0;
        while (used < request.size()) {
            const auto count = ::read(master, request.data() + used, request.size() - used);
            check(count > 0); used += count;
        }
        request[1] = 0x3e; request[7] = 0x10;
        auto crc = checksum(request.data() + 4, 8);
        request[12] = crc & 0xff; request[13] = crc >> 8;
        // 一个完整但CRC损坏的包不能完成事务，随后有效包应能重新同步。
        auto bad = request; bad[12] ^= 1;
        check(::write(master, bad.data(), bad.size()) == static_cast<ssize_t>(bad.size()));
        auto wrong = make_frame(kPitchSpeed, 123); wrong[1] = 0x3e; wrong[7] = 0x10;
        crc = checksum(wrong.data() + 4, 8); wrong[12] = crc & 0xff; wrong[13] = crc >> 8;
        check(::write(master, wrong.data(), wrong.size()) == static_cast<ssize_t>(wrong.size()));
        // 拆分回包仍须在同一个总截止时间内完成。
        check(::write(master, request.data(), 5) == 5);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        check(::write(master, request.data() + 5, request.size() - 5) == static_cast<ssize_t>(request.size() - 5));
        return;
    });
    std::uint16_t reply = 0;
    check(port.transact(kYawSpeed, 2048, reply) == 0 && reply == 2048); responder.join();
    auto noise = std::thread([master] {
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
        const std::uint8_t byte = 0;
        while (std::chrono::steady_clock::now() < until) {
            check(::write(master, &byte, 1) == 1);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return;
    });
    const auto begin = std::chrono::steady_clock::now();
    check(port.transact(kPitchSpeed, 2048, reply) != 0);
    const auto elapsed = std::chrono::steady_clock::now() - begin;
    noise.join();
    check(elapsed < std::chrono::milliseconds(400)); // 连续垃圾字节不能不断延长事务。
    // 故障被锁住，即使迟到包可读也不能完成下一次移动。
    check(port.transact(kYawSpeed, 4096, reply) != 0);
    check(port.emergency_zero() != 0); // 写入不等于可信停止应答。
    port.close_port(); ::close(master);
    return 0;
}

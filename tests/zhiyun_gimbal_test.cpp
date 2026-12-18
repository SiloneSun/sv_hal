#include "hal_adaptor/zhiyun/zhiyun_gimbal.h"
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <fcntl.h>
#include <poll.h>
#include <thread>
#include <unistd.h>
namespace {
using namespace bsp_308g::zhiyun;
void check(bool value) { if (!value) { std::abort(); } return; }
// 真实适配层+真实POSIX串口，伪终端另一端只模拟云台协议，不替代被测实现。
class peer {
public:
    peer()
    {
        master = ::posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC); check(master >= 0);
        check(::grantpt(master) == 0 && ::unlockpt(master) == 0);
        path = ::ptsname(master);
        keeper = ::open(path.c_str(), O_RDWR | O_NOCTTY | O_CLOEXEC); check(keeper >= 0);
        thread = std::thread(&peer::run, this);
    }
    ~peer()
    {
        closing = true; thread.join(); ::close(keeper); ::close(master);
    }
    bool wait_zeros(unsigned expected)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
        while (zeros < expected && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return zeros >= expected;
    }
    std::string path;
    std::atomic<unsigned> zeros{0}, nonzero_yaw{0}, turns{0}, centers{0};
    std::atomic<unsigned> zeros_at_turn{0};
    std::atomic<std::uint16_t> drop{0xffff};
    std::atomic<bool> drop_power_after_enable{false};
private:
    void run()
    {
        frame bytes{}; std::size_t used = 0;
        while (!closing) {
            pollfd item{master, POLLIN, 0};
            if (::poll(&item, 1, 20) <= 0) { continue; }
            const auto count = ::read(master, bytes.data() + used, bytes.size() - used);
            if (count <= 0) { continue; }
            used += count; if (used < bytes.size()) { continue; } used = 0;
            const std::uint16_t command = bytes[8] | (bytes[9] << 8);
            std::uint16_t value = bytes[10] | (bytes[11] << 8);
            if (command == kYawSpeed || command == kPitchSpeed || command == kRollSpeed) {
                if (value == 2048) { ++zeros; }
                else if (command == kYawSpeed) { ++nonzero_yaw; }
            }
            if (command == kCenter && value == kTurnBackParameter) { zeros_at_turn = zeros.load(); ++turns; }
            if (command == kCenter && value == kRecenterParameter) { ++centers; }
            if (command == kEnable && drop_power_after_enable) { drop = kPowerStatus; }
            if (command == drop) { continue; }
            if (command == kPowerStatus) { value = 1; }
            if (command == kErrorStatus) { value = 0; }
            auto reply = make_frame(command, value); reply[1] = 0x3e; reply[7] = 0x10;
            const auto crc = checksum(reply.data() + 4, 8);
            reply[12] = crc & 0xff; reply[13] = crc >> 8;
            check(::write(master, reply.data(), reply.size()) == static_cast<ssize_t>(reply.size()));
        }
        return;
    }
    int master{-1}, keeper{-1}; std::thread thread; std::atomic<bool> closing{false};
};
}
int main()
{
    {
        peer device; hal_adaptor::zhiyun_gimbal gimbal(device.path, 100);
        check(gimbal.capabilities().turn_back && gimbal.turn_back() == hal::CONTROL_INVALID_STATE);
        check(device.turns == 0 && gimbal.initialize() == 0);
        check(gimbal.set_velocity({1, 0, 0}) == 0 && gimbal.turn_back() == 0);
        check(device.turns == 1 && device.centers == 0 && device.zeros_at_turn >= 3);
        check(!gimbal.status().stop_acknowledged); // 应答不表示机械已停止。
        check(gimbal.recenter() == 0 && device.centers == 1 && device.turns == 1);
    }
    {
        peer device; hal_adaptor::zhiyun_gimbal gimbal(device.path, 100);
        check(gimbal.initialize() == 0); device.drop = kCenter;
        check(gimbal.turn_back() == hal::CONTROL_TIMED_OUT && device.wait_zeros(6));
        check(device.turns == 1 && gimbal.status().link_fault);
    }
    {
        peer device; device.drop = kPowerStatus;
        hal_adaptor::zhiyun_gimbal gimbal(device.path, 100);
        check(gimbal.initialize() != 0);
        check(device.wait_zeros(3));
        const auto state = gimbal.status(); check(!state.initialized && state.link_fault && !state.stop_acknowledged);
    }
    {
        peer device; hal_adaptor::zhiyun_gimbal gimbal(device.path, 100);
        check(gimbal.initialize() == 0); device.drop = kPitchSpeed;
        check(gimbal.set_velocity({1, 1, 1}) != 0);
        check(device.nonzero_yaw == 1 && device.wait_zeros(3));
        check(gimbal.status().link_fault && !gimbal.status().stop_acknowledged);
        check(gimbal.set_velocity({1, 0, 0}) != 0);
    }
    {
        peer device; hal_adaptor::zhiyun_gimbal gimbal(device.path, 100);
        check(gimbal.initialize() == 0 && gimbal.set_velocity({1, 1, 1}) == 0);
        device.drop = kPowerStatus;
        check(gimbal.refresh_status() != 0 && device.wait_zeros(3));
        check(gimbal.status().link_fault && !gimbal.status().stop_acknowledged);
    }
    {
        peer device; hal_adaptor::zhiyun_gimbal gimbal(device.path, 100);
        check(gimbal.initialize() == 0); device.drop_power_after_enable = true;
        check(gimbal.enable_motors(true) != 0);
        check(device.wait_zeros(6)); // 正常前置清零 + 查询失败后的紧急清零。
        check(gimbal.status().link_fault && !gimbal.status().motors_known);
    }
    {
        peer device; hal_adaptor::zhiyun_gimbal gimbal(device.path, 100);
        check(gimbal.initialize() == 0); device.drop = kCenter;
        check(gimbal.recenter() != 0 && device.wait_zeros(6));
        check(gimbal.status().link_fault && !gimbal.status().stop_acknowledged);
    }
    return 0;
}

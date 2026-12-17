#ifndef BSP_ZHIYUN_SERIAL_H
#define BSP_ZHIYUN_SERIAL_H
#include "zhiyun_protocol.h"
#include <string>
namespace bsp_308g::zhiyun {
// 仅由适配层在互斥锁内访问；每次收发共享一个steady_clock截止时间。
class serial_port {
public:
    ~serial_port();
    serial_port() = default;
    serial_port(const serial_port&) = delete;
    serial_port& operator=(const serial_port&) = delete;
    int open_port(const std::string& path, unsigned timeout_ms);
    void close_port();
    int transact(std::uint16_t command, std::uint16_t parameter, std::uint16_t& reply);
    // 故障后只允许发送零速，不再信任回包，也不清除故障。
    int emergency_zero();
private:
    std::string device_path;
    int fd{-1};
    unsigned timeout{100};
    bool fault{false};
};
}
#endif

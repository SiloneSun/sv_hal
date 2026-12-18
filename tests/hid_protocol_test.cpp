#include "app/hid/hid_protocol.h"
#include <cstdlib>
namespace {
void check(bool value) { if (!value) { std::abort(); } return; }
}
int main()
{
    using namespace sx_app::snh;
    const std::string vector = "123456789";
    check(crc16(reinterpret_cast<const std::uint8_t*>(vector.data()), vector.size()) == 0x31c3);
    message source{1, kHello, 7, 0, "{\"protocol\":\"SNH/1\"}"};
    const auto reports = encode(source);
    check(reports.size() == 1 && reports[0][0] == kReportId && reports[0][1] == 0x53);
    packet part;
    check(decode(reports[0], part));
    assembler collected;
    auto complete = collected.accept(part, 0);
    check(complete && complete->body == source.body && complete->request_id == 7);
    // 独立Python按SNH/1说明生成的固定hello报告，含Report ID；与主机TS交叉核对。
    const auto host_hello = encode({1, kHello, 7, 0, "{\"protocol\":\"SNH/1\",\"host\":\"sn_webhid/0.1\"}"});
    const wire_report golden0{{0xaa,0x53,0x4e,0x01,0x01,0x01,0x00,0x07,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x02,0x00,0x2a,0x7b,0x22,0x70,0x72,0x6f,0x74,0x6f,0x63,0x6f,0x6c,0x22,0x3a,0x22,0x53,0x4e,0x48,0x2f,0x31,0x22,0x2c,0x22,0x68,0x6f,0x73,0x74,0x22,0x3a,0x22,0x73,0x6e,0x5f,0x77,0x65,0x62,0x68,0x69,0x64,0x2f,0x30,0x2e,0x31,0x22,0xc9,0x8f}};
    check(host_hello.at(0) == golden0);
    const wire_report golden1{{0xaa,0x53,0x4e,0x01,0x01,0x01,0x00,0x07,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x01,0x00,0x02,0x00,0x01,0x7d,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x6e,0x8d}};
    check(host_hello.at(1) == golden1);
    auto broken = reports[0]; broken[20] ^= 1; check(!decode(broken, part));
    source.body = std::string(300, 'x');
    const auto fragments = encode(source);
    for (std::size_t i = fragments.size(); i > 0; --i) {
        check(decode(fragments[i - 1], part)); complete = collected.accept(part, 1);
    }
    check(complete && complete->body == source.body);
    // 相同分包幂等，不同内容不能合并。
    check(decode(fragments[0], part)); check(!collected.accept(part, 10));
    check(!collected.accept(part, 11));
    part.payload[0] ^= 1;
    check(!collected.accept(part, 12) && collected.size() == 0);
    check(decode(fragments[0], part)); collected.accept(part, 20);
    check(decode(fragments[1], part)); collected.accept(part, 2021);
    check(collected.size() == 1); // 旧分包超时，新的单包未组成完整消息。
    collected.clear();
    for (unsigned i = 1; i <= kMaxAssemblies; ++i) { part.request_id = i; collected.accept(part, 0); }
    check(collected.size() == kMaxAssemblies);
    part.request_id = 100; check(!collected.accept(part, 0) && collected.size() == kMaxAssemblies);
    // CRC正确但padding/长度错误仍拒绝。
    auto invalid = reports[0]; invalid[61] = 1;
    auto crc = crc16(invalid.data() + 1, 61); invalid[62] = crc & 255; invalid[63] = crc >> 8;
    check(!decode(invalid, part));
    return 0;
}

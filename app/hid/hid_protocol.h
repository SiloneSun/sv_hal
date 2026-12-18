#ifndef SX_APP_HID_PROTOCOL_H
#define SX_APP_HID_PROTOCOL_H
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>
namespace sx_app::snh {
// 本地独立实现SNH/1，与sn_webhid按协议交互，不包含上位机源码。
constexpr std::uint8_t kReportId = 0xaa;
constexpr std::size_t kWireBytes = 64, kDataBytes = 63, kChunkBytes = 42;
constexpr std::size_t kMaxMessageBytes = 16384, kMaxAssemblies = 16;
constexpr std::uint16_t kMaxParts = (kMaxMessageBytes + kChunkBytes - 1) / kChunkBytes;
constexpr std::uint64_t kAssemblyTimeoutMs = 2000;
constexpr std::uint16_t kHello = 1, kStatus = 2, kCamera = 0x100, kCameraResult = 0x101, kGimbal = 0x200;
using wire_report = std::array<std::uint8_t, kWireBytes>;
struct message {
    std::uint8_t kind{1};
    std::uint16_t command{0};
    std::uint32_t request_id{0}, session{0};
    std::string body;
};
struct packet : message { std::uint16_t index{0}, count{0}; std::string payload; };
std::uint16_t crc16(const std::uint8_t* bytes, std::size_t count);
bool decode(const wire_report& bytes, packet& out);
std::vector<wire_report> encode(const message& value);
// 仅收发线程访问；now_ms为单调时间，重复包不延长截止时间。
class assembler {
public:
    std::optional<message> accept(const packet& part, std::uint64_t now_ms);
    void clear();
    std::size_t size() const { return entries.size(); }
private:
    struct entry { packet first; std::uint64_t expires{0}; std::map<std::uint16_t, std::string> parts; };
    using key = std::array<std::uint32_t, 4>;
    std::map<key, entry> entries;
};
}
#endif

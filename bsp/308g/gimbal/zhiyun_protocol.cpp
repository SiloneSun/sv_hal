#include "zhiyun_protocol.h"
#include <algorithm>
#include <cmath>
namespace bsp_308g::zhiyun {
std::uint16_t checksum(const std::uint8_t* bytes, std::size_t size)
{
    std::uint16_t crc = 0;
    for (std::size_t i = 0; i < size; ++i) {
        crc ^= static_cast<std::uint16_t>(bytes[i]) << 8;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 0x8000) ? (crc << 1) ^ 0x1021 : crc << 1;
        }
    }
    return crc;
}
std::uint16_t encode_speed(float speed)
{
    if (!std::isfinite(speed) || std::abs(speed) < 0.1f) { return 2048; }
    speed = std::clamp(speed, -1.0f, 1.0f);
    const auto raw = static_cast<std::uint16_t>(std::abs(speed) * 1720.0f + 328.0f);
    return speed >= 0 ? 2048 + raw : 2048 - raw;
}
frame make_frame(std::uint16_t command, std::uint16_t value)
{
    frame bytes{{0x24, 0x3c, 8, 0, 0x18, 0x12, 0, 1}};
    bytes[8] = command & 0xff; bytes[9] = command >> 8;
    bytes[10] = value & 0xff; bytes[11] = value >> 8;
    const auto crc = checksum(bytes.data() + 4, 8);
    bytes[12] = crc & 0xff; bytes[13] = crc >> 8;
    return bytes;
}
reply_error validate_reply(const frame& bytes, std::uint16_t command)
{
    if (bytes[0] != 0x24 || bytes[1] != 0x3e) { return reply_error::prefix; }
    if (bytes[2] != 8 || bytes[3] != 0) { return reply_error::length; }
    if (bytes[4] != 0x18 || bytes[5] != 0x12) { return reply_error::event; }
    if (bytes[6] != 0) { return reply_error::frame_id; }
    // 回包交换源/目的地址：云台(1) -> 外部设备(0)。发送仍为0x01。
    if (bytes[7] != 0x10) { return reply_error::address; }
    if ((bytes[8] | (bytes[9] << 8)) != command) { return reply_error::command; }
    if (checksum(bytes.data() + 4, 8) != (bytes[12] | (bytes[13] << 8))) { return reply_error::crc; }
    return reply_error::none;
}
const char* reply_error_name(reply_error error)
{
    switch (error) {
    case reply_error::none: return "none";
    case reply_error::prefix: return "prefix";
    case reply_error::length: return "length";
    case reply_error::event: return "event";
    case reply_error::frame_id: return "frame_id";
    case reply_error::address: return "address";
    case reply_error::command: return "command";
    case reply_error::crc: return "crc";
    }
    return "unknown";
}
bool parse_reply(const frame& bytes, std::uint16_t command, std::uint16_t& value)
{
    if (validate_reply(bytes, command) != reply_error::none) { return false; }
    value = bytes[10] | (bytes[11] << 8);
    return true;
}
}

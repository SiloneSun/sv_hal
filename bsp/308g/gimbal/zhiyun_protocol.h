#ifndef BSP_ZHIYUN_PROTOCOL_H
#define BSP_ZHIYUN_PROTOCOL_H
#include <array>
#include <cstdint>
#include <cstddef>
namespace bsp_308g::zhiyun {
// 协议/速度映射参考sv_stream_demo/gimbal/gimbal_controller.{h,cpp}，
// 本地独立重写；不链接或包含参考应用。CRC为CCITT，初值0，多项式0x1021。
constexpr std::uint16_t kPitchSpeed = 0x1001, kRollSpeed = 0x1002, kYawSpeed = 0x1003;
constexpr std::uint16_t kEnable = 0xc003, kDisable = 0xc004, kCenter = 0xc021;
// 参数参考sv_stream_demo/gimbal/gimbal_controller.h的RETURN_CENTER/RETURN_HEAD。
constexpr std::uint16_t kRecenterParameter = 0, kTurnBackParameter = 1;
constexpr std::uint16_t kPowerStatus = 0x0007, kErrorStatus = 0x40a6;
using frame = std::array<std::uint8_t, 14>;
std::uint16_t checksum(const std::uint8_t* bytes, std::size_t size);
std::uint16_t encode_speed(float speed);
frame make_frame(std::uint16_t command, std::uint16_t value);
enum class reply_error { none, prefix, length, event, frame_id, address, command, crc };
reply_error validate_reply(const frame& bytes, std::uint16_t command);
const char* reply_error_name(reply_error error);
bool parse_reply(const frame& bytes, std::uint16_t command, std::uint16_t& value);
}
#endif

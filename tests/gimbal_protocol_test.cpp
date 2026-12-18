#include "bsp/308g/gimbal/zhiyun_protocol.h"
#include <cstdlib>
#include <cmath>
namespace {
void check(bool value) { if (!value) { std::abort(); } return; }
}
int main()
{
    using namespace bsp_308g::zhiyun;
    const std::uint8_t standard[]{'1','2','3','4','5','6','7','8','9'};
    check(checksum(standard, sizeof(standard)) == 0x31c3);
    check(encode_speed(0) == 2048 && encode_speed(0.09f) == 2048);
    check(encode_speed(1) == 4096 && encode_speed(-1) == 0);
    auto frame = make_frame(kYawSpeed, 2048);
    check(frame[0] == 0x24 && frame[1] == 0x3c && frame[8] == 3 && frame[9] == 0x10);
    // 模拟协议回包，并重新计算CRC；错误命令、长度、CRC均不能被接受。
    frame[1] = 0x3e; frame[7] = 0x10;
    const auto crc = checksum(frame.data() + 4, 8);
    frame[12] = crc & 0xff; frame[13] = crc >> 8;
    std::uint16_t value = 0;
    check(parse_reply(frame, kYawSpeed, value) && value == 2048);
    check(!parse_reply(frame, kPitchSpeed, value));
    check(validate_reply(frame, kPitchSpeed) == reply_error::command);
    for (const auto index : {0, 2, 4, 6, 7, 12}) {
        auto invalid = frame; invalid[index] ^= 1;
        const reply_error expected = index == 0 ? reply_error::prefix : index == 2 ? reply_error::length :
            index == 4 ? reply_error::event : index == 6 ? reply_error::frame_id :
            index == 7 ? reply_error::address : reply_error::crc;
        check(validate_reply(invalid, kYawSpeed) == expected && !parse_reply(invalid, kYawSpeed, value));
    }
    // 2026-12-17板端实际READ_POWER_STATUS回包；独立固定数据，不用发送构造器生成。
    const bsp_308g::zhiyun::frame actual{{0x24,0x3e,0x08,0x00,0x18,0x12,0x00,0x10,0x07,0x00,0x01,0x00,0xb0,0x12}};
    check(parse_reply(actual, kPowerStatus, value) && value == 1);
    auto wrong_address = actual; wrong_address[7] = 0x01;
    const auto wrong_crc = checksum(wrong_address.data() + 4, 8);
    wrong_address[12] = wrong_crc & 0xff; wrong_address[13] = wrong_crc >> 8;
    value = 0x4321;
    check(validate_reply(wrong_address, kPowerStatus) == reply_error::address);
    check(!parse_reply(wrong_address, kPowerStatus, value) && value == 0x4321);
    check(make_frame(kPowerStatus, 0)[7] == 0x01);
    frame[10] ^= 1; check(!parse_reply(frame, kYawSpeed, value));
    return 0;
}

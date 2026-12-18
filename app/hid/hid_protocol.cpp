#include "hid_protocol.h"
#include <algorithm>
#include <stdexcept>
#include <utility>
namespace sx_app::snh {
namespace {
std::uint16_t read16(const std::uint8_t* p) { return p[0] | (std::uint16_t(p[1]) << 8); }
std::uint32_t read32(const std::uint8_t* p)
{ return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) | (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24); }
void put16(std::uint8_t* p, std::uint16_t v) { p[0] = v & 255; p[1] = v >> 8; return; }
void put32(std::uint8_t* p, std::uint32_t v)
{ for (unsigned i = 0; i < 4; ++i) { p[i] = (v >> (i * 8)) & 255; } return; }
}
std::uint16_t crc16(const std::uint8_t* bytes, std::size_t count)
{
    std::uint16_t crc = 0;
    for (std::size_t i = 0; i < count; ++i) {
        crc ^= std::uint16_t(bytes[i]) << 8;
        for (unsigned bit = 0; bit < 8; ++bit) { crc = crc & 0x8000 ? (crc << 1) ^ 0x1021 : crc << 1; }
    }
    return crc;
}
bool decode(const wire_report& bytes, packet& out)
{
    if (bytes[0] != kReportId) { return false; }
    const auto* d = bytes.data() + 1;
    if (d[0] != 0x53 || d[1] != 0x4e || d[2] != 1 || (d[3] != 1 && d[3] != 2) || crc16(d, 61) != read16(d + 61)) { return false; }
    const auto index = read16(d + 14), count = read16(d + 16);
    const auto length = d[18];
    if (!read32(d + 6) || !count || count > kMaxParts || index >= count || !length || length > kChunkBytes ||
        (index + 1 < count && length != kChunkBytes) || std::size_t(index) * kChunkBytes + length > kMaxMessageBytes ||
        std::any_of(d + 19 + length, d + 61, [](std::uint8_t b) { return b != 0; })) { return false; }
    packet valid;
    valid.kind = d[3]; valid.command = read16(d + 4); valid.request_id = read32(d + 6); valid.session = read32(d + 10);
    valid.index = index; valid.count = count;
    valid.payload.assign(reinterpret_cast<const char*>(d + 19), length);
    out = std::move(valid); return true;
}
std::vector<wire_report> encode(const message& value)
{
    if ((value.kind != 1 && value.kind != 2) || !value.request_id || value.body.empty() || value.body.size() > kMaxMessageBytes) {
        throw std::invalid_argument("invalid SNH message");
    }
    const auto count = (value.body.size() + kChunkBytes - 1) / kChunkBytes;
    std::vector<wire_report> reports(count);
    for (std::size_t i = 0; i < count; ++i) {
        auto& report = reports[i]; report.fill(0); report[0] = kReportId; auto* d = report.data() + 1;
        d[0] = 0x53; d[1] = 0x4e; d[2] = 1; d[3] = value.kind;
        put16(d + 4, value.command); put32(d + 6, value.request_id); put32(d + 10, value.session);
        put16(d + 14, static_cast<std::uint16_t>(i)); put16(d + 16, static_cast<std::uint16_t>(count));
        const auto length = std::min(kChunkBytes, value.body.size() - i * kChunkBytes);
        d[18] = static_cast<std::uint8_t>(length);
        std::copy_n(value.body.data() + i * kChunkBytes, length, d + 19);
        put16(d + 61, crc16(d, 61));
    }
    return reports;
}
std::optional<message> assembler::accept(const packet& part, std::uint64_t now_ms)
{
    // decode为公开边界；此处也保护直接调用，不能假定测试或其他调用方都先decode。
    if (!part.request_id || !part.count || part.count > kMaxParts || part.index >= part.count || part.payload.empty() ||
        part.payload.size() > kChunkBytes || (part.index + 1 < part.count && part.payload.size() != kChunkBytes) ||
        std::size_t(part.index) * kChunkBytes + part.payload.size() > kMaxMessageBytes) { return std::nullopt; }
    for (auto it = entries.begin(); it != entries.end();) {
        if (it->second.expires <= now_ms) { it = entries.erase(it); } else { ++it; }
    }
    const key identity{{part.kind, part.command, part.request_id, part.session}};
    auto found = entries.find(identity);
    if (found == entries.end()) {
        if (entries.size() >= kMaxAssemblies) { return std::nullopt; }
        found = entries.emplace(identity, entry{part, now_ms + kAssemblyTimeoutMs, {}}).first;
    }
    auto& current = found->second;
    const auto old = current.parts.find(part.index);
    if (current.first.count != part.count || (old != current.parts.end() && old->second != part.payload)) {
        entries.erase(found); return std::nullopt;
    }
    current.parts[part.index] = part.payload;
    if (current.parts.size() != part.count) { return std::nullopt; }
    message complete{part.kind, part.command, part.request_id, part.session, {}};
    for (std::uint16_t i = 0; i < part.count; ++i) { complete.body += current.parts.at(i); }
    entries.erase(found); return complete;
}
void assembler::clear() { entries.clear(); return; }
}

#include "hid_json.h"
#include "hid_protocol.h"
#include <charconv>
#include <cmath>
#include <cstring>
#include <set>
#include <new>
#include <stdexcept>
namespace sx_app::snh {
namespace {
bool hex_quad(const std::string& text, std::size_t& pos, unsigned& value)
{
    if (text.size() - pos < 4) { return false; }
    value = 0;
    for (unsigned i = 0; i < 4; ++i) {
        const char c = text[pos++]; unsigned digit = 0;
        if (c >= '0' && c <= '9') { digit = c - '0'; }
        else if (c >= 'a' && c <= 'f') { digit = c - 'a' + 10; }
        else if (c >= 'A' && c <= 'F') { digit = c - 'A' + 10; }
        else { return false; }
        value = (value << 4) | digit;
    }
    return true;
}
bool scan_string(const std::string& text, std::size_t& pos)
{
    if (pos >= text.size() || text[pos++] != '"') { return false; }
    while (pos < text.size()) {
        const auto c = static_cast<unsigned char>(text[pos++]);
        if (c == '"') { return true; }
        if (c < 0x20) { return false; }
        if (c != '\\') { continue; }
        if (pos == text.size()) { return false; }
        const char escape = text[pos++];
        if (escape == 'u') {
            unsigned code = 0;
            if (!hex_quad(text, pos, code) || !code) { return false; }
            if (code >= 0xd800 && code <= 0xdbff) {
                if (text.size() - pos < 6 || text[pos++] != '\\' || text[pos++] != 'u') { return false; }
                unsigned low = 0;
                if (!hex_quad(text, pos, low) || low < 0xdc00 || low > 0xdfff) { return false; }
            } else if (code >= 0xdc00 && code <= 0xdfff) { return false; }
        } else if (std::string("\"\\/bfnrt").find(escape) == std::string::npos) { return false; }
    }
    return false;
}
void skip_space(const std::string& text, std::size_t& pos)
{
    while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t' || text[pos] == '\r' || text[pos] == '\n')) { ++pos; }
    return;
}
bool digit(char c) { return c >= '0' && c <= '9'; }
bool scan_number(const std::string& text, std::size_t& pos)
{
    if (pos < text.size() && text[pos] == '-') { ++pos; }
    if (pos == text.size()) { return false; }
    if (text[pos] == '0') { ++pos; }
    else {
        if (text[pos] < '1' || text[pos] > '9') { return false; }
        while (pos < text.size() && digit(text[pos])) { ++pos; }
    }
    if (pos < text.size() && text[pos] == '.') {
        ++pos; if (pos == text.size() || !digit(text[pos])) { return false; }
        while (pos < text.size() && digit(text[pos])) { ++pos; }
    }
    if (pos < text.size() && (text[pos] == 'e' || text[pos] == 'E')) {
        ++pos; if (pos < text.size() && (text[pos] == '+' || text[pos] == '-')) { ++pos; }
        if (pos == text.size() || !digit(text[pos])) { return false; }
        while (pos < text.size() && digit(text[pos])) { ++pos; }
    }
    return true;
}
bool strict_flat_json(const std::string& text)
{
    std::size_t pos = 0, members = 0;
    skip_space(text, pos);
    if (pos == text.size() || text[pos++] != '{') { return false; }
    skip_space(text, pos);
    if (pos < text.size() && text[pos] == '}') { ++pos; skip_space(text, pos); return pos == text.size(); }
    while (pos < text.size() && ++members <= 16) {
        if (!scan_string(text, pos)) { return false; }
        skip_space(text, pos);
        if (pos == text.size() || text[pos++] != ':') { return false; }
        skip_space(text, pos);
        if (pos == text.size() || (text[pos] == '"' ? !scan_string(text, pos) : !scan_number(text, pos))) { return false; }
        skip_space(text, pos);
        if (pos == text.size()) { return false; }
        const char separator = text[pos++];
        if (separator == '}') { skip_space(text, pos); return pos == text.size(); }
        if (separator != ',') { return false; }
        skip_space(text, pos);
    }
    return false;
}
bool utf8(const std::string& text)
{
    for (std::size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i++]);
        if (!lead) { return false; }
        if (lead < 0x80) { continue; }
        unsigned count = 0; std::uint32_t value = 0, minimum = 0;
        if (lead >= 0xc2 && lead <= 0xdf) { count = 1; value = lead & 31; minimum = 0x80; }
        else if (lead >= 0xe0 && lead <= 0xef) { count = 2; value = lead & 15; minimum = 0x800; }
        else if (lead >= 0xf0 && lead <= 0xf4) { count = 3; value = lead & 7; minimum = 0x10000; }
        else { return false; }
        if (text.size() - i < count) { return false; }
        for (unsigned j = 0; j < count; ++j) {
            const auto byte = static_cast<unsigned char>(text[i++]);
            if ((byte & 0xc0) != 0x80) { return false; }
            value = (value << 6) | (byte & 63);
        }
        if (value < minimum || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff)) { return false; }
    }
    return true;
}
}
json parse_request(const std::string& text)
{
    // SNH/1所有请求都是平面对象。限制字节数、嵌套深度（构建宏16）、字段数和重复键。
    // cJSON字符串使用NUL结尾，拒绝转义NUL，避免命令/键名被截短后意外匹配。
    if (text.empty() || text.size() > kMaxMessageBytes || !utf8(text) || !strict_flat_json(text)) { return {}; }
    const char* end = nullptr;
    json result(cJSON_ParseWithLengthOpts(text.c_str(), text.size() + 1, &end, 1));
    if (!result || !cJSON_IsObject(result.get())) { return {}; }
    std::set<std::string> seen;
    for (const auto* child = result->child; child; child = child->next) {
        if (!child->string || std::strlen(child->string) > 64 || !seen.emplace(child->string).second || seen.size() > 16 ||
            (!cJSON_IsString(child) && !cJSON_IsNumber(child)) ||
            (cJSON_IsNumber(child) && !std::isfinite(child->valuedouble))) { return {}; }
    }
    return result;
}
bool fields(const cJSON* root, std::initializer_list<const char*> names)
{
    std::size_t size = 0;
    for (const auto* item = root->child; item; item = item->next) { ++size; }
    if (size != names.size()) { return false; }
    for (const auto* name : names) { if (!cJSON_GetObjectItemCaseSensitive(root, name)) { return false; } }
    return true;
}
bool text_field(const cJSON* root, const char* key, std::string& value)
{
    const auto* item = cJSON_GetObjectItemCaseSensitive(root, key);
    if (!cJSON_IsString(item) || !item->valuestring) { return false; }
    value = item->valuestring; return true;
}
bool number_field(const cJSON* root, const char* key, double low, double high, double& value)
{
    const auto* item = cJSON_GetObjectItemCaseSensitive(root, key);
    if (!cJSON_IsNumber(item) || !std::isfinite(item->valuedouble) || item->valuedouble < low || item->valuedouble > high) { return false; }
    value = item->valuedouble; return true;
}
bool id_field(const cJSON* root, const char* key, std::uint64_t& value)
{
    std::string text;
    if (!text_field(root, key, text) || text.empty() || text.size() > 20 || text.find_first_not_of("0123456789") != std::string::npos) { return false; }
    const auto converted = std::from_chars(text.data(), text.data() + text.size(), value);
    return converted.ec == std::errc{} && converted.ptr == text.data() + text.size() && value != 0;
}
json new_object()
{
    json result(cJSON_CreateObject()); if (!result) { throw std::bad_alloc(); } return result;
}
void add_text(cJSON* root, const char* key, const std::string& value)
{ if (!cJSON_AddStringToObject(root, key, value.c_str())) { throw std::bad_alloc(); } return; }
void add_number(cJSON* root, const char* key, double value)
{ if (!std::isfinite(value)) { throw std::invalid_argument("nonfinite JSON number"); } if (!cJSON_AddNumberToObject(root, key, value)) { throw std::bad_alloc(); } return; }
void add_bool(cJSON* root, const char* key, bool value)
{ if (!cJSON_AddBoolToObject(root, key, value)) { throw std::bad_alloc(); } return; }
void add_object(cJSON* root, const char* key, json value)
{
    if (!cJSON_AddItemToObject(root, key, value.get())) { throw std::bad_alloc(); }
    value.release(); return;
}
std::string serialize(const cJSON* value)
{
    char* raw = cJSON_PrintUnformatted(value);
    if (!raw) { throw std::bad_alloc(); }
    std::unique_ptr<char, decltype(&cJSON_free)> owned(raw, &cJSON_free);
    std::string result(raw);
    if (result.size() > kMaxMessageBytes) { throw std::length_error("SNH response too large"); }
    return result;
}
std::string status_reply(int status) { return "{\"status\":" + std::to_string(status) + "}"; }
}

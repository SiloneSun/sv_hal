#ifndef SX_APP_HID_JSON_H
#define SX_APP_HID_JSON_H
#include "third_party/cjson/cJSON.h"
#include <initializer_list>
#include <memory>
#include <string>
#include <cstdint>
namespace sx_app::snh {
struct json_deleter { void operator()(cJSON* value) const { cJSON_Delete(value); return; } };
using json = std::unique_ptr<cJSON, json_deleter>;
json parse_request(const std::string& text);
bool fields(const cJSON* root, std::initializer_list<const char*> names);
bool text_field(const cJSON* root, const char* key, std::string& value);
bool number_field(const cJSON* root, const char* key, double low, double high, double& value);
bool id_field(const cJSON* root, const char* key, std::uint64_t& value);
json new_object();
void add_text(cJSON* root, const char* key, const std::string& value);
void add_number(cJSON* root, const char* key, double value);
void add_bool(cJSON* root, const char* key, bool value);
void add_object(cJSON* root, const char* key, json value);
std::string serialize(const cJSON* value);
std::string status_reply(int status);
}
#endif

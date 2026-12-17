#ifndef SX_APP_WEB_TEST_FORM_H
#define SX_APP_WEB_TEST_FORM_H
#include "app/testing/test_control.h"
#include <charconv>
#include <map>
#include <sstream>
#include <locale>

namespace sx_app {
inline bool parse_test_form(const std::multimap<std::string, std::string>& fields, test_config& config)
{
    for (const auto& field : fields) { if (fields.count(field.first) != 1) { return false; } }
    const auto kind = fields.find("case");
    if (kind == fields.end()) { return false; }
    if (kind->second == "preview_cycle") { config.selected = test_case::preview_cycle; }
    else if (kind->second == "recording_cycle") { config.selected = test_case::recording_cycle; }
    else if (kind->second == "combined_cycle") { config.selected = test_case::combined_cycle; }
    else if (kind->second == "rotation_cycle") { config.selected = test_case::rotation_cycle; }
    else if (kind->second == "monkey") { config.selected = test_case::monkey; }
    else { return false; }
    const auto number = [&fields](const char* key, std::uint32_t& output) {
        const auto found = fields.find(key);
        if (found == fields.end() || found->second.empty()) { return false; }
        const auto& text = found->second;
        const auto result = std::from_chars(text.data(), text.data() + text.size(), output);
        return result.ec == std::errc{} && result.ptr == text.data() + text.size();
    };
    if (config.selected == test_case::monkey) {
        if (fields.size() != 5 || !number("seed", config.seed) ||
            !number("operations", config.operations) || !config.operations || config.operations > 10000) { return false; }
    } else if (fields.size() != 4 || !number("rounds", config.rounds) || !config.rounds || config.rounds > 10000) { return false; }
    return number("interval_ms", config.interval_ms) && config.interval_ms >= 100 && config.interval_ms <= 60000 &&
        number("active_ms", config.active_ms) && config.active_ms >= 1000 && config.active_ms <= 5000;
}
// 全部字符串来自内部固定标识/操作名，不插入用户输入或任意文件路径。
inline std::string test_status_json(const test_snapshot& value, const std::string& session)
{
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::boolalpha << "{\"session\":\"" << session << "\",\"id\":\"" << value.id
        << "\",\"state\":\"" << test_state_name(value.state) << "\",\"active\":" << value.active
        << ",\"stop_requested\":" << value.stop_requested << ",\"case\":\"" << test_case_name(value.config.selected)
        << "\",\"rounds\":" << value.config.rounds << ",\"interval_ms\":" << value.config.interval_ms
        << ",\"active_ms\":" << value.config.active_ms << ",\"seed\":" << value.config.seed
        << ",\"operations\":" << value.config.operations << ",\"algorithm_version\":" << value.algorithm_version
        << ",\"completed_operations\":" << value.completed_operations << ",\"completed_rounds\":" << value.completed_rounds
        << ",\"elapsed_ms\":" << value.elapsed_ms << ",\"current_step\":\"" << value.current_step
        << "\",\"failure\":\"" << value.failure << "\",\"failure_status\":" << value.failure_status
        << ",\"cleanup_status\":" << value.cleanup_status << ",\"recent_steps\":[";
    bool first = true;
    for (const auto& step : value.recent_steps) {
        if (!first) { out << ','; }
        first = false;
        out << "{\"number\":\"" << step.number << "\",\"round\":" << step.round
            << ",\"operation\":\"" << step.operation << "\",\"status\":" << step.status
            << ",\"elapsed_ms\":" << step.elapsed_ms << ",\"action_number\":" << step.action_number
            << ",\"random_state\":" << step.random_state << ",\"forced\":" << step.forced
            << ",\"before_state\":\"" << step.before_state << "\",\"after_state\":\"" << step.after_state << "\"}";
    }
    out << "]}";
    return out.str();
}
}
#endif

#ifndef APP_WEB_GIMBAL_ROUTES_H
#define APP_WEB_GIMBAL_ROUTES_H
#include "app/control/application_control.h"
#include "gimbal_page.h"
#include <httplib.h>
#include <atomic>
#include <charconv>
#include <locale>
#include <sstream>
namespace sx_app {
// HTTP只解析为App命令、提交并编码结果；不持有或调用云台控制接口。
class gimbal_routes {
public:
    gimbal_routes(application_control& application, const std::string& session, const std::atomic<bool>& accepting)
        : application(application), session(session), accepting(accepting) {}
    void attach(httplib::Server& server)
    {
        server.Get("/gimbal", [](const httplib::Request&, httplib::Response& response) {
            response.set_header("Cache-Control", "no-store");
            response.set_header("X-Content-Type-Options", "nosniff");
            response.set_header("X-Frame-Options", "DENY");
            response.set_content(kGimbalPage, "text/html; charset=utf-8"); return;
        });
        server.Get("/api/gimbal/status", [this](const httplib::Request&, httplib::Response& response) {
            status(response); return;
        });
        server.Post("/api/gimbal/control", [this](const httplib::Request& request, httplib::Response& response) {
            control(request, response); return;
        });
        return;
    }
private:
    static void reply(httplib::Response& response, int status, const std::string& body)
    {
        response.status = status; response.set_header("Cache-Control", "no-store");
        response.set_header("X-Content-Type-Options", "nosniff");
        response.set_content(body, "application/json; charset=utf-8"); return;
    }
    template<class Number> static bool number(const httplib::Request& request, const char* key, Number& value)
    {
        if (request.get_param_value_count(key) != 1) { return false; }
        const auto text = request.get_param_value(key);
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
        return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size();
    }
    void status(httplib::Response& response) const
    {
        const auto value = application.query_gimbal_status();
        std::ostringstream out; out.imbue(std::locale::classic());
        out << std::boolalpha << "{\"session\":\"" << session << "\",\"supported\":" << value.supported
            << ",\"accepting\":" << value.accepting << ",\"busy\":" << value.busy << ",\"owned\":" << value.owned
            << ",\"stop_unconfirmed\":" << value.stop_unconfirmed << ",\"completed_id\":\"" << value.completed_id
            << "\",\"cancelled_id\":\"" << value.cancelled_id << "\",\"last_status\":" << value.last_status
            << ",\"completed_status\":" << value.completed_status
            << ",\"initialized\":" << value.device.initialized << ",\"link_fault\":" << value.device.link_fault
            << ",\"motors_known\":" << value.device.motors_known << ",\"motors_enabled\":" << value.device.motors_enabled
            << ",\"stop_acknowledged\":" << value.device.stop_acknowledged << ",\"device_fault\":" << value.device.device_fault
            << ",\"minimum_speed\":" << value.capabilities.minimum_speed
            << ",\"yaw\":" << value.capabilities.yaw << ",\"pitch\":" << value.capabilities.pitch
            << ",\"roll\":" << value.capabilities.roll << ",\"recenter\":" << value.capabilities.recenter
            << ",\"update_ms\":" << value.timing.update_ms << ",\"input_timeout_ms\":" << value.timing.input_timeout_ms << '}';
        reply(response, 200, out.str()); return;
    }
    void control(const httplib::Request& request, httplib::Response& response)
    {
        if (!accepting.load()) { reply(response, 503, "{\"error\":\"gimbal_unavailable\"}"); return; }
        if (request.get_header_value("X-SV-HAL-Session") != session) {
            reply(response, 409, "{\"error\":\"session_changed_refresh_status\"}"); return;
        }
        if (request.get_header_value("Content-Type") != "application/x-www-form-urlencoded" ||
            request.get_param_value_count("operation") != 1) {
            reply(response, 400, "{\"error\":\"invalid_form\"}"); return;
        }
        const auto operation = request.get_param_value("operation");
        if (operation == "input") {
            std::uint64_t token = 0, sequence = 0; int yaw = 0, pitch = 0, roll = 0, speed = 0;
            if (request.params.size() != 7 || !number(request, "token", token) || !number(request, "sequence", sequence) ||
                !number(request, "yaw", yaw) || !number(request, "pitch", pitch) || !number(request, "roll", roll) ||
                !number(request, "speed", speed) || yaw < -100 || yaw > 100 || pitch < -100 || pitch > 100 ||
                roll < -100 || roll > 100 || speed < 0 || speed > 100) {
                reply(response, 400, "{\"error\":\"invalid_input\"}"); return;
            }
            gimbal_command command;
            command.operation = app_gimbal_operation::input;
            command.token = token; command.sequence = sequence;
            command.yaw = yaw / 100.0f; command.pitch = pitch / 100.0f; command.roll = roll / 100.0f;
            command.speed = speed / 100.0f;
            const int result = application.submit(command).status;
            reply(response, result == 0 ? 200 : 409, "{\"status\":" + std::to_string(result) + "}"); return;
        }
        if (operation == "relinquish") {
            std::uint64_t token = 0;
            if (request.params.size() != 2 || !number(request, "token", token) || token == 0) {
                reply(response, 400, "{\"error\":\"invalid_token\"}"); return;
            }
            gimbal_command command; command.operation = app_gimbal_operation::relinquish; command.token = token;
            const auto result = application.submit(command);
            reply(response, result.status == 0 ? 200 : 409, "{\"status\":" + std::to_string(result.status) + "}"); return;
        }
        if (request.params.size() != 1) { reply(response, 400, "{\"error\":\"unexpected_parameters\"}"); return; }
        if (operation == "acquire") {
            gimbal_command command; command.operation = app_gimbal_operation::acquire;
            const auto token = application.submit(command).token;
            reply(response, token ? 200 : 409, "{\"token\":\"" + std::to_string(token) + "\"}"); return;
        }
        gimbal_command command;
        if (operation == "initialize") { command.operation = app_gimbal_operation::initialize; }
        else if (operation == "release") { command.operation = app_gimbal_operation::release; }
        else if (operation == "enable") { command.operation = app_gimbal_operation::enable; }
        else if (operation == "disable") { command.operation = app_gimbal_operation::disable; }
        else if (operation == "recenter") { command.operation = app_gimbal_operation::recenter; }
        else if (operation == "stop") { command.operation = app_gimbal_operation::stop; }
        else if (operation == "refresh") { command.operation = app_gimbal_operation::refresh; }
        else { reply(response, 400, "{\"error\":\"unknown_operation\"}"); return; }
        const auto result = application.submit(command);
        reply(response, result.status == 0 ? 202 : 409,
              "{\"status\":" + std::to_string(result.status) + ",\"id\":\"" + std::to_string(result.id) + "\"}");
        return;
    }
    application_control& application;
    const std::string& session;
    const std::atomic<bool>& accepting;
};
}
#endif

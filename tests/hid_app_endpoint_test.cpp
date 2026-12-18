#include "app/hid/hid_app_endpoint.h"
#include "app/hid/hid_json.h"
#include "hid_test_endpoint.h"
#include <cstdlib>
#include <array>
namespace {
void check(bool value) { if (!value) { std::abort(); } return; }
int status(const sx_app::snh::message& message) {
    auto parsed = sx_app::snh::parse_request(message.body);
    check(static_cast<bool>(parsed));
    return cJSON_GetObjectItemCaseSensitive(parsed.get(), "status")->valueint;
}
}
int main()
{
    using namespace sx_app::snh;
    hid_test_endpoint app; app_endpoint endpoint(app, 123);
    message request{1, kCamera, 1, 0, "{\"operation\":\"start_preview\"}"};
    check(status(*endpoint.handle(request)) == -3 && app.camera_calls == 0);
    request = {1, kHello, 1, 0, "{\"protocol\":\"SNH/1\",\"host\":\"sn_webhid/0.1\"}"};
    const auto hello = endpoint.handle(request); check(hello && hello->session != 0);
    const auto session = hello->session;
    request = {1, kCamera, 2, session, "{\"operation\":\"prepare_preview\"}"};
    const auto accepted = endpoint.handle(request); check(accepted && status(*accepted) == 0 && app.camera_calls == 1);
    check(endpoint.handle(request)->body == accepted->body && app.camera_calls == 1); // 重复请求不再次提交。
    request.body = "{\"operation\":\"start_preview\"}";
    check(status(*endpoint.handle(request)) == -2 && app.camera_calls == 1);
    request = {1, kCamera, 3, session, "{\"operation\":\"start_preview\",\"operation\":\"stop_preview\"}"};
    check(status(*endpoint.handle(request)) == -2 && app.camera_calls == 1);
    request = {1, kCamera, 4, session, "{\"operation\":\"start_preview\\u0000ignored\"}"};
    check(status(*endpoint.handle(request)) == -2);
    request = {1, kCameraResult, 5, session, "{\"id\":\"42\"}"};
    check(endpoint.handle(request)->body.find("\"result\":0") != std::string::npos);
    request = {1, kStatus, 6, session, "{}"};
    const auto state = endpoint.handle(request); check(state && state->body.find("\"previewPrepared\":false") != std::string::npos && state->body.find("\"completedId\":\"0\"") != std::string::npos);
    request = {1, kGimbal, 7, session, "{\"operation\":\"acquire\"}"};
    check(endpoint.handle(request)->body.find("\"token\":\"55\"") != std::string::npos);
    request = {1, kGimbal, 8, session, "{\"operation\":\"input\",\"token\":\"55\",\"sequence\":1,\"yaw\":1,\"pitch\":0,\"roll\":0,\"speed\":0.5}"};
    check(status(*endpoint.handle(request)) == 0 && app.last.yaw == 1 && app.last.speed == .5f);
    const auto before = app.gimbal_calls.load(); endpoint.handle(request); check(app.gimbal_calls == before); // 重放不能续期。
    request = {1, kGimbal, 9, session, "{\"operation\":\"input\",\"token\":\"56\",\"sequence\":2,\"yaw\":1,\"pitch\":0,\"roll\":0,\"speed\":1}"};
    check(status(*endpoint.handle(request)) == -2 && app.gimbal_calls == before);
    request = {1, kGimbal, 10, session, "{\"operation\":\"relinquish\",\"token\":\"99\"}"};
    check(status(*endpoint.handle(request)) == 0 && app.releases == 0);
    endpoint.reset(); check(app.releases == 1);
    request = {1, kGimbal, 11, session, "{\"operation\":\"stop\"}"}; check(status(*endpoint.handle(request)) == -3);
    request = {1, kHello, 1, 0, "{\"protocol\":\"SNH/1\",\"host\":\"sn_webhid/0.1\"}"};
    const auto reconnect = endpoint.handle(request); check(reconnect && reconnect->session != session);
    const auto new_session = reconnect->session;
    for (std::uint32_t id = 2; id < 70; ++id) { endpoint.handle({1, kCamera, id, new_session, "{\"operation\":\"stop_preview\"}"}); }
    const auto old_count = app.camera_calls.load();
    check(status(*endpoint.handle({1, kCamera, 2, new_session, "{\"operation\":\"stop_preview\"}"})) == -4 && app.camera_calls == old_count);
    check(!parse_request("{\"a\":true}") && !parse_request("{\"a\":{}}") && !parse_request("{} trailing"));
    check(!parse_request(std::string("{\"a\":\"") + char(0xff) + "\"}"));
    const std::array<const char*, 10> malformed{{
        R"({"operation":"start_preview\u000gignored"})",
        R"({"operation\u000gignored":"start_preview"})",
        R"({"n":01})", R"({"n":+1})", R"({"n":.1})", R"({"n":1.})", R"({"n":1e})",
        R"({"n":NaN})", R"({"n":Infinity})", R"({"operation":"bad\x00"})"}};
    std::uint32_t malformed_id = 70;
    for (const auto* body : malformed) {
        check(!parse_request(body));
        check(status(*endpoint.handle({1, kCamera, malformed_id++, new_session, body})) == -2);
    }
    check(app.camera_calls == old_count);
    check(!parse_request("{\"operation\":\"start_preview\n\"}")); // 未转义换行。
    check(static_cast<bool>(parse_request(R"({"n":-1.25e+2,"text":"\u4e91\u53f0"})")));
    return 0;
}

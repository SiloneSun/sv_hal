#include "application_controller.h"
#include "app/gimbal/gimbal_controller.h"
#include <utility>
namespace sx_app {
namespace {
gimbal_command_reply command_reply(gimbal_submission result) { return {result.status, result.id, 0}; }
}
// 仅在接收/结束时短暂持锁；不能持生命周期锁等待测试或相机控制器。
class application_controller::submission_guard {
public:
    explicit submission_guard(application_controller& owner) : owner(owner), active(owner.beginSubmission()) {}
    ~submission_guard() { if (active) { owner.endSubmission(); } }
    explicit operator bool() const { return active; }
    submission_guard(const submission_guard&) = delete;
    submission_guard& operator=(const submission_guard&) = delete;
private:
    application_controller& owner;
    bool active;
};
bool application_controller::beginSubmission()
{
    std::lock_guard<std::mutex> lock(mutex);
    if (!accepting) { return false; }
    ++in_flight; return true;
}
void application_controller::endSubmission()
{
    std::lock_guard<std::mutex> lock(mutex);
    --in_flight;
    if (!in_flight) { submissions_finished.notify_all(); }
    return;
}
bool application_controller::isAccepting() const
{
    std::lock_guard<std::mutex> lock(mutex); return accepting;
}
application_controller::application_controller(camera_control& camera, test_control* tests,
    std::unique_ptr<hal::gimbal_hal> device, gimbal_timing timing)
    : camera(camera), tests(tests), gimbal(std::make_unique<gimbal_controller>(std::move(device), timing)) {}
application_controller::~application_controller() { close(); }
submission application_controller::submit(const camera_command& command)
{
    const submission_guard admitted(*this);
    return admitted ? camera.submit(command) : submission{submission_status::closed, 0};
}
test_submission application_controller::submit(const start_test_command& command)
{
    const submission_guard admitted(*this);
    return admitted && tests ? tests->start_test(command.config) : test_submission{};
}
bool application_controller::submit(const stop_test_command& command)
{
    const submission_guard admitted(*this);
    return admitted && tests && tests->stop_test(command.id);
}
gimbal_command_reply application_controller::submit(const gimbal_command& command)
{
    const submission_guard admitted(*this);
    if (!admitted) { return {hal::CONTROL_INVALID_STATE, 0, 0}; }
    if (!gimbal->snapshot().supported) { return {hal::CONTROL_UNSUPPORTED, 0, 0}; }
    // App负责业务分发，HTTP路由不能取得云台对象或调用它的方法。
    switch (command.operation) {
    case app_gimbal_operation::initialize: return initializeGimbal();
    case app_gimbal_operation::release: return releaseGimbal();
    case app_gimbal_operation::enable: return enableGimbal(true);
    case app_gimbal_operation::disable: return enableGimbal(false);
    case app_gimbal_operation::recenter: return recenterGimbal();
    case app_gimbal_operation::turn_back: return turnBackGimbal();
    case app_gimbal_operation::stop: return stopGimbal();
    case app_gimbal_operation::refresh: return refreshGimbal();
    case app_gimbal_operation::acquire: return acquireGimbal();
    case app_gimbal_operation::input: return updateGimbalJoystick(command);
    case app_gimbal_operation::relinquish: return relinquishGimbal(command.token);
    }
    return {hal::CONTROL_INVALID_ARGUMENT, 0, 0};
}
gimbal_command_reply application_controller::initializeGimbal()
{ return command_reply(gimbal->submit(gimbal_operation::initialize)); }
gimbal_command_reply application_controller::releaseGimbal()
{ return command_reply(gimbal->submit(gimbal_operation::release)); }
gimbal_command_reply application_controller::enableGimbal(bool enabled)
{ return command_reply(gimbal->submit(enabled ? gimbal_operation::enable : gimbal_operation::disable)); }
gimbal_command_reply application_controller::turnBackGimbal()
{ return command_reply(gimbal->submit(gimbal_operation::turn_back)); }
gimbal_command_reply application_controller::recenterGimbal()
{ return command_reply(gimbal->submit(gimbal_operation::recenter)); }
gimbal_command_reply application_controller::stopGimbal()
{ return command_reply(gimbal->submit(gimbal_operation::stop)); }
gimbal_command_reply application_controller::refreshGimbal()
{ return command_reply(gimbal->submit(gimbal_operation::refresh)); }
gimbal_command_reply application_controller::acquireGimbal()
{
    const auto token = gimbal->acquire();
    return {token ? hal::CONTROL_OK : hal::CONTROL_WOULD_BLOCK, 0, token};
}
gimbal_command_reply application_controller::updateGimbalJoystick(const gimbal_command& command)
{
    return {gimbal->input(command.token, command.sequence,
        {command.yaw, command.pitch, command.roll}, command.speed), 0, 0};
}
gimbal_command_reply application_controller::relinquishGimbal(std::uint64_t token)
{
    if (!token) { return {hal::CONTROL_INVALID_ARGUMENT, 0, 0}; }
    gimbal->relinquish(token); return {hal::CONTROL_OK, 0, 0};
}
std::optional<camera_result> application_controller::query_camera_command_result(std::uint64_t id) const
{ return camera.query(id); }
camera_control_snapshot application_controller::query_camera_status() const
{
    const bool active = isAccepting();
    auto value = camera.query_status(); value.accepting = active && value.accepting; return value;
}
std::optional<test_snapshot> application_controller::query_test_status() const
{
    return tests ? std::optional<test_snapshot>{tests->test_status()} : std::nullopt;
}
gimbal_snapshot application_controller::query_gimbal_status() const { return gimbal->snapshot(); }
void application_controller::close()
{
    {
        std::lock_guard<std::mutex> lock(mutex); accepting = false;
    }
    // 先停止云台线程，不让其他已接收业务的慢文件操作延迟本次停速。
    // 不持App锁等待；先前接收的请求可以完成，关闭开始后拒绝新提交。
    gimbal->close();
    std::unique_lock<std::mutex> lock(mutex);
    submissions_finished.wait(lock, [this] { return in_flight == 0; });
    return;
}
}

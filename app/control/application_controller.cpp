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
application_controller::application_controller() : init_thread(std::this_thread::get_id()) {}
application_controller::~application_controller() { close(); }
template<class T> int application_controller::push_borrowed(T*& target, T& value)
{
    std::lock_guard<std::mutex> lock(mutex);
    if (std::this_thread::get_id() != init_thread || frozen || closed) { return hal::CONTROL_INVALID_STATE; }
    if (target && target != &value) { return hal::CONTROL_RESOURCE_BUSY; }
    target = &value; return hal::CONTROL_OK;
}
int application_controller::push_camera(camera_control& value) { return push_borrowed(camera, value); }
int application_controller::push_tests(test_control& value) { return push_borrowed(tests, value); }
int application_controller::push_uac(uac_control& value) { return push_borrowed(audio, value); }
int application_controller::push_gimbal(std::unique_ptr<hal::gimbal_hal> device, gimbal_timing timing)
{
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (std::this_thread::get_id() != init_thread || frozen || closed) { return hal::CONTROL_INVALID_STATE; }
        if (gimbal) { return hal::CONTROL_RESOURCE_BUSY; }
        if (!device) { return hal::CONTROL_INVALID_ARGUMENT; }
    }
    // capabilities查询和线程创建可能调用外部代码，不能持App锁；失败临时对象也锁外析构。
    auto created = std::make_unique<gimbal_controller>(std::move(device), timing);
    std::lock_guard<std::mutex> lock(mutex);
    if (closed || frozen) { return hal::CONTROL_INVALID_STATE; }
    gimbal = std::move(created); return hal::CONTROL_OK;
}
int application_controller::start()
{
    std::lock_guard<std::mutex> lock(mutex);
    if (std::this_thread::get_id() != init_thread || closed) { return hal::CONTROL_INVALID_STATE; }
    frozen = true; accepting = true; return hal::CONTROL_OK;
}
int application_controller::revoke(capability)
{ return hal::CONTROL_UNSUPPORTED; }
application_controller::control_entries application_controller::entries() const
{
    std::lock_guard<std::mutex> lock(mutex);
    return {camera, tests, audio, gimbal.get()};
}
submission application_controller::submit(const camera_command& command)
{
    const submission_guard admitted(*this);
    return admitted && camera ? camera->submit(command) : submission{submission_status::closed, 0};
}
uac_submission application_controller::submit(const uac_command& command)
{
    const submission_guard admitted(*this);
    if (!admitted) { return {hal::CONTROL_INVALID_STATE, 0}; }
    return audio ? audio->submit(command) : uac_submission{};
}
std::optional<uac_result> application_controller::query_uac_command_result(std::uint64_t id) const
{ const auto endpoint = entries().audio; return endpoint ? endpoint->query(id) : std::optional<uac_result>{}; }
uac_snapshot application_controller::query_uac_status() const
{
    const auto endpoint = entries().audio;
    auto value = endpoint ? endpoint->snapshot() : uac_snapshot{};
    value.accepting = isAccepting() && value.accepting; return value;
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
    if (!gimbal || !gimbal->snapshot().supported) { return {hal::CONTROL_UNSUPPORTED, 0, 0}; }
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
{ const auto endpoint = entries().camera; return endpoint ? endpoint->query(id) : std::optional<camera_result>{}; }
camera_control_snapshot application_controller::query_camera_status() const
{
    const bool active = isAccepting();
    const auto endpoint = entries().camera;
    camera_control_snapshot value;
    if (!endpoint) {
        value.accepting = false; value.state_query_status = hal::CONTROL_UNSUPPORTED;
        for (std::size_t i = 0; i < kCameraOperations.size(); ++i) { value.operations[i].operation = kCameraOperations[i]; }
        return value;
    }
    value = endpoint->query_status(); value.accepting = active && value.accepting; return value;
}
std::optional<test_snapshot> application_controller::query_test_status() const
{
    const auto endpoint = entries().tests;
    return endpoint ? std::optional<test_snapshot>{endpoint->test_status()} : std::nullopt;
}
gimbal_snapshot application_controller::query_gimbal_status() const
{
    const auto endpoint = entries().gimbal;
    auto value = endpoint ? endpoint->snapshot() : gimbal_snapshot{};
    value.accepting = isAccepting() && value.accepting; return value;
}
void application_controller::close()
{
    gimbal_controller* endpoint;
    {
        std::lock_guard<std::mutex> lock(mutex); accepting = false; closed = true;
        endpoint = gimbal.get();
    }
    // 先停止云台线程，不让其他已接收业务的慢文件操作延迟本次停速。
    // 不持App锁等待；先前接收的请求可以完成，关闭开始后拒绝新提交。
    if (endpoint) { endpoint->close(); }
    std::unique_lock<std::mutex> lock(mutex);
    submissions_finished.wait(lock, [this] { return in_flight == 0; });
    return;
}
}

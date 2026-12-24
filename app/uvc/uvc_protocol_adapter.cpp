#include "uvc_protocol_adapter.h"
#include "utils/logging.h"
namespace sx_app {
uvc_protocol_adapter::uvc_protocol_adapter(application_control& application, std::unique_ptr<hal::uvc_device> backend)
    : app(application), device(std::move(backend)) {}
uvc_protocol_adapter::~uvc_protocol_adapter()
{
    try { abort(); } catch (...) { SV_LOG_ERROR("uvc", "UVC protocol destructor cleanup failed"); }
}
int uvc_protocol_adapter::abort()
{
    // App销毁前的scope guard必须调用beginRelease+abort；析构重试不再访问App。
    {
        std::lock_guard<std::mutex> lock(mutex);
        closing = true; desired.reset(); ++generation; changed.notify_all();
    }
    {
        std::lock_guard<std::mutex> guard(control_mutex);
        control_token = control_session = control_sequence = control_request_id = 0;
        last_control_reply = {}; last_control_request = {};
    }
    if (!device) { return hal::CONTROL_OK; }
    device->request_release();
    return device->release();
}

int uvc_protocol_adapter::prepareUvc(const std::string& path)
{
    // 生命周期管理者串行调用；不提交相机命令，不选择Sensor/编码尺寸。
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (closing) { return hal::CONTROL_INVALID_STATE; }
        if (preparation_requested) {
            const int state = device->preparation_status();
            return state == hal::CONTROL_WOULD_BLOCK ? hal::CONTROL_OK : state;
        }
    }
    const int status = device ? device->prepare(*this, path) : hal::CONTROL_UNSUPPORTED;
    if (status == hal::CONTROL_OK) {
        std::lock_guard<std::mutex> lock(mutex);
        preparation_requested = true;
    }
    return status;
}
int uvc_protocol_adapter::preparation_status() const
{
    std::lock_guard<std::mutex> lock(mutex);
    if (closing || !preparation_requested) { return hal::CONTROL_INVALID_STATE; }
    return device->preparation_status();
}
int uvc_protocol_adapter::start_stream(const hal::uvc_stream_config& config) { return request(config); }
int uvc_protocol_adapter::stop_stream() { return request(std::nullopt); }
int uvc_protocol_adapter::request(const std::optional<hal::uvc_stream_config>& config)
{
    // 序列化SDK启停回调；不持此锁执行App或硬件操作。
    std::lock_guard<std::mutex> callback(callback_mutex);
    std::unique_lock<std::mutex> lock(mutex);
    if (closing) { return config ? hal::CONTROL_INVALID_STATE : hal::CONTROL_OK; }
    // SDK可能在prepare返回前立刻请求流；由平台回调保证其已可处理本次请求。
    desired = config;
    const auto current = ++generation;
    changed.notify_all();
    const bool done = changed.wait_for(lock, std::chrono::seconds(5),
        [this, current] { return closing || completed >= current; });
    if (!done) {
        // 超时不取消已执行的硬件操作；新代次强制收尾，tick等待旧命令完成后补偿释放。
        desired.reset(); ++generation; changed.notify_all();
        return hal::CONTROL_TIMED_OUT;
    }
    return closing ? hal::CONTROL_INVALID_STATE : last_status;
}
void uvc_protocol_adapter::request_keyframe()
{
    std::lock_guard<std::mutex> lock(mutex);
    if (!closing) { idr_requested = true; changed.notify_all(); }
    return;
}
void uvc_protocol_adapter::tick()
{
    if (request_id) {
        const auto result = app.query_camera_command_result(request_id);
        if (!result || result->state == request_state::queued || result->state == request_state::executing) { return; }
        request_id = 0;
        const int status = result->camera_status.value_or(hal::CONTROL_INVALID_STATE);
        if (step == phase::stop || step == phase::cleanup) {
            cleanup_error = status;
            if (status != hal::CONTROL_OK) {
                SV_LOG_ERROR("uvc", "UVC cleanup incomplete: status=%d; next release retries retained camera resources", status);
            }
        }
        if (status != 0) {
            failure = status;
            if (step == phase::start) { step = phase::cleanup; }
            else { step = phase::idle; }
        } else {
            switch (step) {
            case phase::stop: step = phase::start; break;
            case phase::start: case phase::cleanup: step = phase::idle; break;
            case phase::idle: break;
            }
        }
    }
    std::optional<hal::uvc_stream_config> target;
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (processing != generation) {
            processing = generation; step = phase::stop; failure = 0;
        }
        target = desired;
        if (!target && step == phase::start) { step = phase::idle; }
        if (step == phase::idle && completed != processing) {
            completed = processing; last_status = failure; changed.notify_all();
            if (failure) { SV_LOG_ERROR("uvc", "UVC App transaction failed: status=%d", failure); }
        }
    }
    camera_command command;
    if (step == phase::idle) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (!idr_requested || closing) { return; }
        }
        command.operation = camera_operation::request_uvc_keyframe;
        // 不占用事务request_id，IDR只表达一次请求，不把结果混入启动事务。
        const auto accepted = app.submit(command);
        if (accepted.status == submission_status::accepted) {
            std::lock_guard<std::mutex> lock(mutex);
            idr_requested = false;
        }
        return;
    }
    switch (step) {
    case phase::stop: case phase::cleanup: command.operation = camera_operation::stop_uvc; break;
    case phase::start: command.operation = camera_operation::start_uvc; command.uvc = *target; break;
    case phase::idle: return;
    }
    const auto accepted = app.submit(command);
    if (accepted.status == submission_status::accepted) { request_id = accepted.id; }
    else if (accepted.status != submission_status::queue_full) {
        std::lock_guard<std::mutex> lock(mutex);
        if (step == phase::stop || step == phase::cleanup) { cleanup_error = hal::CONTROL_RESOURCE_BUSY; }
        step = phase::idle; completed = processing; last_status = hal::CONTROL_RESOURCE_BUSY;
        changed.notify_all();
    }
    // 满队列时保留待办，主线程继续排空后再次提交，停止请求不丢失。
    return;
}
void uvc_protocol_adapter::wait_for_work(std::chrono::milliseconds interval)
{
    std::unique_lock<std::mutex> lock(mutex);
    changed.wait_for(lock, interval);
    return;
}
void uvc_protocol_adapter::beginReleaseUvc()
{
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (!closing) { closing = true; desired.reset(); ++generation; changed.notify_all(); }
    }
    control_disconnected();
    if (device) { device->request_release(); }
    return;
}
bool uvc_protocol_adapter::settled() const
{
    std::lock_guard<std::mutex> lock(mutex);
    return closing && !request_id && step == phase::idle && completed == generation;
}
int uvc_protocol_adapter::cleanup_status() const { return cleanup_error; }
int uvc_protocol_adapter::releaseUvc()
{
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (!preparation_requested && !closing) { return hal::CONTROL_OK; }
    }
    if (!settled()) { return hal::CONTROL_WOULD_BLOCK; }
    const int status = device ? device->release() : hal::CONTROL_OK;
    const int final_status = status != hal::CONTROL_OK ? status : cleanup_error;
    if (final_status == hal::CONTROL_OK) {
        std::lock_guard<std::mutex> lock(mutex);
        preparation_requested = false;
        closing = false;
        desired.reset();
        generation = completed = processing = request_id = 0;
        idr_requested = false;
        step = phase::idle;
        failure = cleanup_error = last_status = 0;
    }
    // 失败保留释放屏障；成功后同一对象可再次prepare。
    return final_status;
}
std::unique_ptr<uvc_protocol> create_uvc_protocol_adapter(application_control& app, std::unique_ptr<hal::uvc_device> backend)
{
    return std::make_unique<uvc_protocol_adapter>(app, std::move(backend));
}

}

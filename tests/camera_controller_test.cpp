#include "app/control/camera_controller.h"
#include "hal/hal_node_factory.h"
#include <cstdlib>
#include <thread>
#include <condition_variable>
#include <mutex>

namespace {
void check(bool value) { if (!value) { std::abort(); } return; }
class unsupported_factory final : public hal::node_factory {
public:
    std::int32_t query_node_support(hal::HW_TYPE, hal::node_id) const override { return hal::CONTROL_UNSUPPORTED; }
protected:
    hal::node_creation_result create_node(hal::HW_TYPE, hal::node_id) override
    { return {hal::CONTROL_UNSUPPORTED, nullptr}; }
};

// 使用真实camera执行prepare，平台能力查询处受控等待，确定覆盖执行中关闭。
class waiting_factory final : public hal::node_factory {
public:
    std::int32_t query_node_support(hal::HW_TYPE, hal::node_id) const override
    {
        std::unique_lock<std::mutex> lock(mutex);
        entered = true;
        ready.notify_all();
        ready.wait(lock, [this] { return released; });
        return hal::CONTROL_UNSUPPORTED;
    }
    mutable std::mutex mutex;
    mutable std::condition_variable ready;
    mutable bool entered{false};
    mutable bool released{false};
protected:
    hal::node_creation_result create_node(hal::HW_TYPE, hal::node_id) override
    { return {hal::CONTROL_UNSUPPORTED, nullptr}; }
};

void test_close_during_execution()
{
    using namespace sx_app;
    waiting_factory factory;
    hal::pipeline device_pipeline(factory.create_pipeline_backend());
    check(device_pipeline.init() == 0);
    camera_service camera(factory, device_pipeline);
    uvc_service uvc(factory, device_pipeline);
    video_coordinator device(camera, uvc, device_pipeline);
    camera_controller control(device);
    const auto active = control.submit({camera_operation::prepare_preview, {}});
    const auto pending = control.submit({camera_operation::stop_preview, {}});
    std::thread closer([&] {
        {
            std::unique_lock<std::mutex> lock(factory.mutex);
            factory.ready.wait(lock, [&] { return factory.entered; });
        }
        check(control.query(active.id)->state == request_state::executing);
        check(control.query_status().active_request == active.id);
        for (const auto& operation : control.query_status().operations) {
            check(!operation.enabled && operation.reason == availability_reason::executing);
        }
        control.close();
        check(control.query(pending.id)->state == request_state::cancelled);
        check(control.query(active.id)->state == request_state::executing);
        check(control.submit({camera_operation::stop_preview, {}}).status == submission_status::closed);
        {
            std::lock_guard<std::mutex> lock(factory.mutex);
            factory.released = true;
        }
        factory.ready.notify_all();
    });
    check(control.process_one());
    closer.join();
    check(control.query(active.id)->state == request_state::completed);
    check(control.query(active.id)->camera_status == hal::CONTROL_UNSUPPORTED);
    check(control.query_status().active_request == 0 && !control.query_status().accepting);
    check(!control.process_one());
    return;
}
}

int main()
{
    using namespace sx_app;
    test_close_during_execution();
    unsupported_factory factory;
    hal::pipeline device_pipeline(factory.create_pipeline_backend());
    check(device_pipeline.init() == 0);
    camera_service camera(factory, device_pipeline);
    uvc_service uvc(factory, device_pipeline);
    video_coordinator device(camera, uvc, device_pipeline);
    camera_controller control(device);
    camera_control& endpoint = control;
    const auto token = control.acquire_session();
    check(token && control.query_status().exclusively_owned && !control.acquire_session());
    check(control.submit({camera_operation::stop_preview, {}}).status == submission_status::exclusively_owned);
    check(control.submit_session(*token + 1, {}).status == submission_status::exclusively_owned);
    const auto owned = control.submit_session(*token, {camera_operation::stop_preview, {}});
    check(owned.status == submission_status::accepted && !control.release_session(*token));
    check(control.process_one() && control.query(owned.id)->camera_status == 0);
    check(control.release_session(*token) && !control.query_status().exclusively_owned);
    check(!control.release_session(*token));

    check(endpoint.submit({static_cast<camera_operation>(999), {}}).status == submission_status::invalid_command);
    check(!endpoint.query(0));
    const auto capability_request = endpoint.submit({camera_operation::query_recording_capabilities, {}});
    check(capability_request.status == submission_status::accepted);
    check(control.process_one());
    const auto capability_result = endpoint.query(capability_request.id);
    check(capability_result && capability_result->state == request_state::completed &&
          capability_result->camera_status == hal::CONTROL_INVALID_STATE && !capability_result->capabilities);
    const auto first = endpoint.submit({camera_operation::prepare_preview, {}});
    check(first.status == submission_status::accepted && first.id != 0);
    check(endpoint.query(first.id)->state == request_state::queued);
    check(!control.acquire_session());
    check(!endpoint.query(first.id)->camera_status.has_value());
    for (const auto& operation : endpoint.query_status().operations) {
        check(!operation.enabled && operation.reason == availability_reason::queued);
    }
    // 提交成功不代表相机成功；不支持的平台在真正执行时返回失败。
    check(control.process_one());
    check(endpoint.query(first.id)->state == request_state::completed);
    check(endpoint.query(first.id)->camera_status == hal::CONTROL_UNSUPPORTED);
    check(endpoint.query_status().active_request == 0);
    const auto second = endpoint.submit({camera_operation::stop_preview, {}});
    bool ran = true;
    std::thread wrong_thread([&] { ran = control.process_one(); });
    wrong_thread.join();
    check(!ran && endpoint.query(second.id)->state == request_state::queued);
    check(control.process_one());
    check(endpoint.query(second.id)->camera_status == hal::CONTROL_OK);
    // 不查询/等待结果不会取消已接受命令；终态记录在固定窗口后可过期。
    for (std::size_t i = 0; i < kCameraResultCapacity; ++i) {
        check(endpoint.submit({camera_operation::stop_preview, {}}).status == submission_status::accepted);
        check(control.process_one());
    }
    check(!endpoint.query(first.id));
    std::uint64_t cancelled = 0;
    for (std::size_t i = 0; i < kCameraQueueCapacity; ++i) {
        const auto submitted = endpoint.submit({camera_operation::stop_preview, {}});
        check(submitted.status == submission_status::accepted);
        cancelled = submitted.id;
    }
    check(endpoint.submit({camera_operation::stop_preview, {}}).status == submission_status::queue_full);
    check(endpoint.query_status().pending_requests == kCameraQueueCapacity);
    control.close();
    check(endpoint.query(cancelled)->state == request_state::cancelled);
    check(!endpoint.query(cancelled)->camera_status.has_value());
    check(endpoint.query_status().pending_requests == 0 && !endpoint.query_status().accepting);
    check(endpoint.submit({camera_operation::stop_preview, {}}).status == submission_status::closed);
    check(!control.process_one());
    control.close();
    return 0;
}

#ifndef SX_APP_UAC_SERVICE_H
#define SX_APP_UAC_SERVICE_H
#include "uac_control.h"
#include "hal/hal_node_factory.h"
#include "hal/hal_pipeline.h"
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <thread>
namespace sx_app {
class application_control;
class uac_service final : public uac_control, private hal::uac_event_handler {
public:
    uac_service(hal::node_factory&, hal::pipeline&, std::unique_ptr<hal::uac_device>);
    ~uac_service() override;
    int prepare(application_control&, const hal::audio_config&);
    int release(); // 先关闭提交/唤醒回调，再join，最后撤回自己的媒体申请。
    void tick();
    uac_submission submit(const uac_command&) override;
    std::optional<uac_result> query(std::uint64_t) const override;
    uac_snapshot snapshot() const override;
private:
    int start_audio(const hal::audio_config&) override;
    int stop_audio() override;
    int call_app(const uac_command&);
    int start_media(const hal::audio_config&);
    int release_media();
    void publish(int status);
    hal::node_factory& factory;
    hal::pipeline& graph;
    std::unique_ptr<hal::uac_device> device;
    application_control* application = nullptr;
    const std::thread::id control_thread;
    mutable std::mutex mutex;
    std::condition_variable changed;
    bool closing = true;
    std::uint64_t next_id = 1;
    std::deque<std::pair<std::uint64_t, uac_command>> pending;
    std::map<std::uint64_t, uac_result> results;
    uac_snapshot cached;
    std::chrono::steady_clock::time_point next_statistics{};
};
// 必须在application之后声明，异常展开也先结束USB工作线程。
class uac_service_scope {
public:
    explicit uac_service_scope(uac_service& service) : service(service) {}
    ~uac_service_scope();
    uac_service_scope(const uac_service_scope&) = delete;
    uac_service_scope& operator=(const uac_service_scope&) = delete;
private:
    uac_service& service;
};
}
#endif

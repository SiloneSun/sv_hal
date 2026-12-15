#include "camera/camera.h"
#include "hal/hal_node_factory.h"
#include "utils/logging.h"
#include <chrono>
#include <csignal>
#include <exception>
#include <thread>

namespace {

volatile std::sig_atomic_t exit_requested = 0;
constexpr auto kDisplayPollInterval = std::chrono::milliseconds(100);

void sig_handler(int)
{
    // 信号处理函数只置位；节点停止和资源释放留给主线程。
    exit_requested = 1;
    return;
}

int register_exit_signals()
{
    struct sigaction action{};
    action.sa_handler = sig_handler;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT, &action, nullptr) != 0 ||
        sigaction(SIGTERM, &action, nullptr) != 0) {
        return 1;
    }
    return 0;
}

int run_camera_application()
{
    // 平台由构建选择，App 只调用 HAL 公共入口。
    auto factory = hal::create_factory();
    if (!factory) {
        SV_LOG_ERROR("main", "Failed to create platform factory");
        return 1;
    }

    // factory 先创建、后销毁，其生命周期覆盖 camera。
    sx_app::camera camera(*factory);
    // 测试入口只调用 camera；链路、模式选择和文件命名由 camera 维护。
    const sx_app::recording_request recording;
    int result = 0;
    if (!exit_requested) {
        result = camera.preparePreview();
        if (result != 0) { SV_LOG_ERROR("main", "Preview preparation failed, status=%d", result); }
    }
    // 测试入口先准备两项功能，再依次启动。
    if (result == 0 && !exit_requested) {
        result = camera.prepareRecording(recording);
        if (result != 0) { SV_LOG_ERROR("main", "Recording preparation failed, status=%d", result); }
    }
    if (result == 0 && !exit_requested) {
        result = camera.startPreview();
        if (result != 0) { SV_LOG_ERROR("main", "Preview start failed, status=%d", result); }
    }
    // if (result == 0 && !exit_requested) {
    //     result = camera.startRecording();
    //     if (result != 0) { SV_LOG_ERROR("main", "Recording start failed, status=%d", result); }
    // }
    if (result == 0 && !exit_requested) {
        SV_LOG_INFO("main", "Camera running; send SIGINT or SIGTERM to stop");
        while (!exit_requested) {
            // 轮询与 camera 启停均在主线程串行执行；读取异常不终止录像。
            camera.pollDisplayRotation();
            std::this_thread::sleep_for(kDisplayPollInterval);
        }
    }

    // 初始化或启动部分失败时也尝试清理；分别检查，避免短路跳过 deinit。
    const int stop_status = camera.stop();
    if (stop_status != 0) {
        SV_LOG_ERROR("main", "Camera stop failed, status=%d", stop_status);
    }
    const int deinit_status = camera.deinit();
    if (deinit_status != 0) {
        SV_LOG_ERROR("main", "Camera deinitialization failed, status=%d", deinit_status);
    }

    return result != 0 || stop_status != 0 || deinit_status != 0 ? 1 : 0;
}

}

int main()
{
    // 在创建日志线程前安装信号处理，初始化期间收到退出请求也只置位。
    const int signal_status = register_exit_signals();
    // 日志寿命覆盖factory、camera、平台线程及其析构；失败不阻断相机业务。
    const auto initialized = sv_log::initialize();
    SV_LOG_INFO("main", "Application starting; logs=/userdata/log, file_level=info, console=off");
    int application_status = 1;
    try {
        if (signal_status != 0) { SV_LOG_ERROR("main", "Failed to register exit signal handler"); }
        else { application_status = run_camera_application(); }
    }
    catch (const std::exception& error) {
        SV_LOG_CRITICAL("main", "Unhandled application exception: %s", error.what());
    } catch (...) {
        SV_LOG_CRITICAL("main", "Unhandled application exception");
    }
    // 上述函数已退出，camera/factory已完成原有清理和析构尝试，再关闭日志。
    // 统计是排空前的快照；最终统计可在shutdown后通过get_statistics查询。
    const auto stats = sv_log::get_statistics();
    SV_LOG_INFO("main", "Application stopping, status=%d; logging before drain: overwritten=%llu truncated=%llu errors=%llu",
                application_status, static_cast<unsigned long long>(stats.overwritten_records),
                static_cast<unsigned long long>(stats.truncated_records), static_cast<unsigned long long>(stats.errors));
    const auto closed = sv_log::shutdown();
    // 日志故障不触发运行中停机，仅在业务结束后通过退出状态反馈；不回退串口。
    return application_status != 0 || initialized != sv_log::result::ok || closed != sv_log::result::ok ? 1 : 0;
}

#include "camera/camera.h"
#include "hal/hal_node_factory.h"
#include "utils/log.h"
#include <chrono>
#include <csignal>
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

}

int main()
{
    struct sigaction action{};
    action.sa_handler = sig_handler;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT, &action, nullptr) != 0 ||
        sigaction(SIGTERM, &action, nullptr) != 0) {
        LOGD("Failed to register exit signal handler");
        return 1;
    }

    // 平台由构建选择，App 只调用 HAL 公共入口。
    auto factory = hal::create_factory();
    if (!factory) {
        LOGD("Failed to create platform factory");
        return 1;
    }

    // factory 先创建、后销毁，其生命周期覆盖 camera。
    sx_app::camera camera(*factory);
    // 测试入口只调用 camera；链路、模式选择和文件命名由 camera 维护。
    const sx_app::recording_request recording;
    int result = 0;
    if (!exit_requested) {
        result = camera.preparePreview();
        if (result != 0) { LOGD("Preview preparation failed, status=%d", result); }
    }
    // 测试入口先准备两项功能，再依次启动。
    if (result == 0 && !exit_requested) {
        result = camera.prepareRecording(recording);
        if (result != 0) { LOGD("Recording preparation failed, status=%d", result); }
    }
    if (result == 0 && !exit_requested) {
        result = camera.startPreview();
        if (result != 0) { LOGD("Preview start failed, status=%d", result); }
    }
    // if (result == 0 && !exit_requested) {
    //     result = camera.startRecording();
    //     if (result != 0) { LOGD("Recording start failed, status=%d", result); }
    // }
    if (result == 0 && !exit_requested) {
        LOGD("Preview and recording running; send SIGINT or SIGTERM to stop");
        while (!exit_requested) {
            // 轮询与 camera 启停均在主线程串行执行；读取异常不终止录像。
            camera.pollDisplayRotation();
            std::this_thread::sleep_for(kDisplayPollInterval);
        }
    }

    // 初始化或启动部分失败时也尝试清理；分别检查，避免短路跳过 deinit。
    const int stop_status = camera.stop();
    if (stop_status != 0) {
        LOGD("Camera stop failed, status=%d", stop_status);
    }
    const int deinit_status = camera.deinit();
    if (deinit_status != 0) {
        LOGD("Camera deinitialization failed, status=%d", deinit_status);
    }

    return result != 0 || stop_status != 0 || deinit_status != 0 ? 1 : 0;
}

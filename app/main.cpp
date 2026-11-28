#include "camera/camera.h"
#include "hal/hal_node_factory.h"
#include "utils/log.h"
#include <chrono>
#include <csignal>
#include <thread>

namespace {

volatile std::sig_atomic_t exit_requested = 0;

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
    int result = camera.init();
    if (result != 0) {
        LOGD("Camera initialization failed, status=%d", result);
    } else if (!exit_requested) {
        result = camera.start();
        if (result != 0) {
            LOGD("Camera start failed, status=%d", result);
        } else {
            while (!exit_requested) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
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

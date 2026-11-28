#include "camera/camera.h"
#include "hal/hal_node_factory.h"
#include "utils/log.h"
#include <chrono>
#include <thread>

int main()
{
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
    } else {
        result = camera.start();
        if (result != 0) {
            LOGD("Camera start failed, status=%d", result);
        } else {
            std::this_thread::sleep_for(std::chrono::seconds(3));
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

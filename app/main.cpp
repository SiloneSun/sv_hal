#include "app/testing/test_runner.h"
#ifdef SV_HAL_ENABLE_UAC
#include "audio/uac_service.h"
#endif
#include "camera/camera_service.h"
#include "video/video_coordinator.h"
#include "video/uvc_service.h"
#include "control/camera_controller.h"
#include "control/application_controller.h"
#include "hal/hal_node_factory.h"
#include "utils/logging.h"
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <csignal>
#include <exception>
#include <thread>
#include <utility>
#ifdef SV_HAL_ENABLE_UVC
#include "uvc/uvc_protocol_adapter.h"
#endif
#ifdef SV_HAL_ENABLE_HID
#include "hid/hid_service.h"
#endif
#ifdef SV_HAL_ENABLE_WEB
#include "web/web_server.h"
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <optional>
#endif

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

#ifdef SV_HAL_ENABLE_WEB
std::optional<sx_app::web_config> web_configuration()
{
    sx_app::web_config config;
    if (const auto* address = std::getenv("SV_HAL_WEB_BIND")) {
        config.bind_address = address;
        if (config.bind_address.empty()) { return std::nullopt; }
    }
    if (const auto* text = std::getenv("SV_HAL_WEB_PORT")) {
        const auto end = text + std::strlen(text);
        const auto parsed = std::from_chars(text, end, config.port);
        if (parsed.ec != std::errc{} || parsed.ptr != end || config.port <= 0 || config.port > 65535) {
            return std::nullopt;
        }
    }
    return config;
}
#endif

int run_camera_application()
{
    // 平台由构建选择，App 只调用 HAL 公共入口。
    auto factory = hal::create_factory();
    if (!factory) {
        SV_LOG_ERROR("main", "Failed to create platform factory");
        return 1;
    }

    // App持有公共pipeline；两个service与协调模块借用，factory最后销毁。
    // 声明顺序保证先结束协议回调，再销毁App入口、协调模块和service，最后清理图。
    hal::pipeline pipeline(factory->create_pipeline_backend());
    const int pipeline_init_status = pipeline.init();
    if (pipeline_init_status != hal::CONTROL_OK) {
        SV_LOG_ERROR("main", "Pipeline initialization failed, status=%d", pipeline_init_status);
        return 1;
    }
    sx_app::camera_service camera_business(*factory, pipeline);
#ifdef SV_HAL_ENABLE_UVC
    sx_app::uvc_service uvc(*factory, pipeline, factory->create_uvc(), sx_app::create_uvc_protocol_adapter);
#else
    sx_app::uvc_service uvc(*factory, pipeline);
#endif
#ifdef SV_HAL_ENABLE_UAC
    sx_app::uac_service audio(*factory, pipeline, factory->create_uac());
#endif
#ifdef SV_HAL_ENABLE_UAC
    sx_app::board_recording_service board_recording(*factory, pipeline);
    sx_app::video_coordinator camera(camera_business, uvc, pipeline, &board_recording);
#else
    sx_app::video_coordinator camera(camera_business, uvc, pipeline);
#endif
    // camera变量是App协调入口；相机业务、UVC媒体及节点编排已分属各自模块。
    const sx_app::recording_request recording;
    int result = 0;
    if (!exit_requested) {
        result = camera.preparePreview();
        if (result != 0) { SV_LOG_ERROR("main", "Preview preparation failed, status=%d", result); }
    }
    // UVC开发配置不预热录像，主机拉流时才准备编码分支。
#ifndef SV_HAL_ENABLE_UVC
    // 测试入口先准备两项功能，再依次启动。
    if (result == 0 && !exit_requested) {
        result = camera.prepareRecording(recording);
        if (result != 0) { SV_LOG_ERROR("main", "Recording preparation failed, status=%d", result); }
    }
#endif
    if (result == 0 && !exit_requested) {
        result = camera.startPreview();
        if (result != 0) { SV_LOG_ERROR("main", "Preview start failed, status=%d", result); }
    }
    // if (result == 0 && !exit_requested) {
    //     result = camera.startRecording();
    //     if (result != 0) { SV_LOG_ERROR("main", "Recording start failed, status=%d", result); }
    // }
    // 先保留原启动流程，再把运行期控制交给同线程controller。
    sx_app::camera_controller controller(camera, factory->get_orientation_test_control());
    sx_app::test_recording_files test_files;
    sx_app::test_runner tests(controller, test_files);
    // App持有云台并接收各协议的业务命令；Web只借用App入口。
    // 构造不打开串口、不使能电机，实际通信仍在云台独立线程。
    sx_app::application_controller application;
    const int camera_entry = application.push_camera(controller);
    const int test_entry = application.push_tests(tests);
    auto gimbal_device = factory->create_gimbal();
    const int gimbal_entry = gimbal_device ? application.push_gimbal(std::move(gimbal_device)) : hal::CONTROL_OK;
#ifdef SV_HAL_ENABLE_UAC
    const int audio_entry = application.push_uac(audio);
#else
    const int audio_entry = hal::CONTROL_OK;
#endif
    const int application_start = application.start();
    if (camera_entry || test_entry || gimbal_entry || audio_entry || application_start) {
        SV_LOG_ERROR("main", "App capability initialization failed: camera=%d tests=%d gimbal=%d uac=%d start=%d",
            camera_entry, test_entry, gimbal_entry, audio_entry, application_start);
        result = 1;
    }
#ifdef SV_HAL_ENABLE_UAC
    sx_app::uac_service_scope audio_scope(audio);
    hal::audio_config audio_config;
    if (const char* channels = std::getenv("SV_HAL_UAC_CHANNELS")) {
        if (std::strcmp(channels, "1") == 0) { audio_config.channels = 1; }
        else if (std::strcmp(channels, "2") != 0) { SV_LOG_ERROR("main", "SV_HAL_UAC_CHANNELS must be 1 or 2"); result = 1; }
    }
    if (result == 0 && !exit_requested && audio.prepare(application, audio_config) != 0) {
        SV_LOG_ERROR("main", "UAC service unavailable"); result = 1;
    }
#endif
    // 异常展开时先结束USB回调，再销毁application；service本体在更外层由App持有。
    sx_app::uvc_protocol_scope uvc_scope(uvc);
#ifdef SV_HAL_ENABLE_UVC
    const auto* uvc_path = std::getenv("SV_HAL_UVC_DEVICE");
    if (result == 0 && !exit_requested && uvc.prepareUvc(application, uvc_path ? uvc_path : "") != 0) {
        SV_LOG_ERROR("main", "UVC service unavailable");
        result = 1;
    }
#endif
#ifdef SV_HAL_ENABLE_WEB
    sx_app::web_server web(application);
    if (result == 0 && !exit_requested) {
        const auto config = web_configuration();
        if (!config || !web.start(*config)) {
            SV_LOG_ERROR("main", "Web control unavailable; camera continues running");
        }
    }
#endif
#ifdef SV_HAL_ENABLE_HID
    sx_app::hid_service hid(application);
    if (result == 0 && !exit_requested) {
        const auto* enabled = std::getenv("SV_HAL_HID_ENABLE");
        if (enabled && std::strcmp(enabled, "0") == 0) {
            SV_LOG_INFO("main", "HID disabled by SV_HAL_HID_ENABLE=0");
        } else if (enabled && std::strcmp(enabled, "1") != 0) {
            SV_LOG_ERROR("main", "Invalid SV_HAL_HID_ENABLE; expected 0 or 1");
        } else {
            sx_app::hid_config config;
            if (const auto* device = std::getenv("SV_HAL_HID_DEVICE")) { config.device = device; }
            if (!hid.start(config)) { SV_LOG_ERROR("main", "HID control unavailable; camera continues running"); }
        }
    }
#endif
#ifdef SV_HAL_ENABLE_UVC
    int last_uvc_preparation = hal::CONTROL_WOULD_BLOCK;
#endif
    auto next_display_poll = std::chrono::steady_clock::now();
    if (result == 0 && !exit_requested) {
        SV_LOG_INFO("main", "Camera running; send SIGINT or SIGTERM to stop");
        while (!exit_requested) {
            // 轮询与 camera 启停均在主线程串行执行；读取异常不终止录像。
            tests.tick();
#ifdef SV_HAL_ENABLE_UAC
            audio.tick();
#endif
#ifdef SV_HAL_ENABLE_UVC
            uvc.tick();
            const int preparation = uvc.preparation_status();
            if (preparation != last_uvc_preparation) {
                if (preparation == hal::CONTROL_OK) { SV_LOG_INFO("main", "UVC prepared; awaiting host video specification"); }
                else if (preparation != hal::CONTROL_WOULD_BLOCK) { SV_LOG_ERROR("main", "UVC preparation failed: status=%d", preparation); }
                last_uvc_preparation = preparation;
            }
#endif
            controller.process_one();
            const auto now = std::chrono::steady_clock::now();
            if (now >= next_display_poll) {
                controller.poll_display_rotation();
                next_display_poll = now + kDisplayPollInterval;
            }
#ifdef SV_HAL_ENABLE_UVC
            uvc.wait_for_work(std::chrono::milliseconds(5));
#else
            std::this_thread::sleep_for(kDisplayPollInterval);
#endif
        }
    }

#ifdef SV_HAL_ENABLE_WEB
    web.stop(); // 先停止接收并等待HTTP回调退出，再取消未执行命令及清理相机。
#endif
#ifdef SV_HAL_ENABLE_HID
    hid.stop(); // 先结束HID回调并归还其摇杆控制权，App仍存活。
#endif
#ifdef SV_HAL_ENABLE_UAC
    if (audio.release() != 0) { result = 1; }
#endif
#ifdef SV_HAL_ENABLE_UVC
    uvc.beginReleaseUvc();
    while (!uvc.settled()) {
        uvc.tick();
        controller.process_one();
        uvc.wait_for_work(std::chrono::milliseconds(5));
    }
    if (uvc.releaseUvc() != 0) { result = 1; }
    else { uvc_scope.dismiss(); }
#endif
    // 所有协议前端停止后不再产生任务。测试先结束当前步骤并清理，再关闭控制队列。
    const auto active_test = tests.test_status();
    if (active_test.active) {
        tests.stop_test(active_test.id);
        while (tests.test_status().active) {
            tests.tick();
            controller.process_one();
        }
    }
    application.close();
    controller.close();
    // 初始化或启动部分失败时也尝试清理；分别检查，避免短路跳过 deinit。
    const int stop_status = camera.stop();
    if (stop_status != 0) {
        SV_LOG_ERROR("main", "Camera stop failed, status=%d", stop_status);
    }
    const int deinit_status = camera.deinit();
    if (deinit_status != 0) {
        SV_LOG_ERROR("main", "Camera deinitialization failed, status=%d", deinit_status);
    }

    // 所有协议回调/控制入口结束、两个service撤回各自申请后，由App关闭公共图。
    // 失败保留错误返回；camera和pipeline的析构仍按依赖顺序尽力重试。
    const int pipeline_status = pipeline.deinit();
    if (pipeline_status != hal::CONTROL_OK) {
        SV_LOG_ERROR("main", "Pipeline deinitialization failed, status=%d", pipeline_status);
    }
    return result != 0 || stop_status != 0 || deinit_status != 0 || pipeline_status != 0 ? 1 : 0;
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

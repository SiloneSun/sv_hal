#include "app/camera/camera.h"
#include "hal/hal_node_factory.h"
#include "hal/hal_linux_fb.h"
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

namespace {
void check(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
    return;
}

// 模拟硬件接口，验证 camera 的编排；不访问 Sensor、IQ 文件或 SDK。
class camera_node final : public hal::node {
public:
    camera_node(const std::string& name, bool fail, std::vector<std::string>& events)
        : node(name == "sensor" ? 0 : 1, 1),
          m_name(name), m_fail(fail), m_events(events) {}
    std::int8_t init() override {
        m_events.push_back("init " + m_name);
        return m_fail ? hal::CONTROL_INVALID_STATE : hal::CONTROL_OK;
    }
    std::int8_t deinit() override { m_events.push_back("deinit " + m_name); return 0; }
    std::int8_t start() override { m_events.push_back("start " + m_name); return 0; }
    std::int8_t stop() override { m_events.push_back("stop " + m_name); return 0; }
protected:
    std::int32_t get_output_media_info(std::uint32_t index, hal::media_info& info) const override {
        if (index != 0) { return hal::CONTROL_INVALID_ARGUMENT; }
        info = {170, 304, hal::pixel_format::NV12, 30, 1};
        return 0;
    }
    std::int8_t connect_next(hal::node&, std::uint32_t, std::uint32_t) override {
        m_events.push_back("connect " + m_name); return 0;
    }
    std::int8_t disconnect_next(hal::node&, std::uint32_t, std::uint32_t) override {
        m_events.push_back("disconnect " + m_name); return 0;
    }
private:
    std::string m_name;
    bool m_fail;
    std::vector<std::string>& m_events;
};

class camera_fb final : public hal::hal_linux_fb {
public:
    camera_fb(bool fail, bool& fail_start, bool& fail_stop, std::vector<std::string>& events)
        : hal_linux_fb(1, 0), m_fail(fail), m_fail_start(fail_start),
          m_fail_stop(fail_stop), m_events(events) {}
    std::int8_t init() override {
        m_events.push_back("init fb");
        return m_fail ? hal::CONTROL_INVALID_STATE : hal::CONTROL_OK;
    }
    std::int8_t deinit() override { m_events.push_back("deinit fb"); return 0; }
    std::int8_t start() override {
        m_events.push_back("start fb");
        return m_fail_start ? hal::CONTROL_INVALID_STATE : hal::CONTROL_OK;
    }
    std::int8_t stop() override {
        m_events.push_back("stop fb");
        return m_fail_stop ? hal::CONTROL_INVALID_STATE : hal::CONTROL_OK;
    }
private:
    bool m_fail;
    bool& m_fail_start;
    bool& m_fail_stop;
    std::vector<std::string>& m_events;
};

class camera_factory final : public hal::node_factory {
public:
    bool fail_isp = false;
    bool fail_scl = false;
    bool fail_fb = false;
    bool fail_start_fb = false;
    bool fail_stop_fb = false;
    std::vector<std::string> events;
    std::shared_ptr<hal::node> create_hal_adaptor(hal::HW_TYPE type) override {
        if (type == hal::HW_TYPE_SENSOR) { return std::make_shared<camera_node>("sensor", false, events); }
        if (type == hal::HW_TYPE_ISP) { return std::make_shared<camera_node>("isp", fail_isp, events); }
        if (type == hal::HW_TYPE_SCL) { return std::make_shared<camera_node>("scl", fail_scl, events); }
        if (type == hal::HW_TYPE_LINUX_FB) {
            return std::make_shared<camera_fb>(fail_fb, fail_start_fb, fail_stop_fb, events);
        }
        return nullptr;
    }
};
}

int main()
{
    // 直接使用功能接口：准备不启动，停止后可重启，释放后可重新准备。
    {
        camera_factory preview_factory;
        sx_app::camera preview(preview_factory);
        check(preview.startPreview() == hal::CONTROL_INVALID_STATE,
              "startPreview before preparation must fail");
        check(preview.preparePreview() == 0, "preparePreview");
        for (const auto& event : preview_factory.events) {
            check(event.find("start ") != 0, "preparePreview must not start nodes");
        }
        preview_factory.events.clear();
        check(preview.preparePreview() == 0 && preview_factory.events.empty(),
              "preparePreview must be idempotent");
        check(preview.releasePreview() == 0, "release without starting");
        check(preview.startPreview() == hal::CONTROL_INVALID_STATE,
              "released preview must not start");
        check(preview.preparePreview() == 0 && preview.startPreview() == 0,
              "prepare and start after release");
        check(preview.stopPreview() == 0, "stopPreview");
        preview_factory.events.clear();
        check(preview.startPreview() == 0, "restart prepared preview");
        check(preview_factory.events == std::vector<std::string>{
                  "start fb", "start scl", "start isp", "start sensor"},
              "restart must reuse nodes and connections");
        check(preview.releasePreview() == 0, "release running preview");
        preview_factory.events.clear();
        check(preview.releasePreview() == 0 && preview.stopPreview() == 0 &&
                  preview_factory.events.empty(), "empty preview cleanup is idempotent");
        preview_factory.fail_fb = true;
        check(preview.preparePreview() != 0, "preparePreview propagates failure");
        check(preview.startPreview() == hal::CONTROL_INVALID_STATE,
              "failed preparation must prevent startPreview");
        preview_factory.fail_fb = false;
        check(preview.preparePreview() == 0 && preview.releasePreview() == 0,
              "preparation failure must allow retry");
        check(preview.preparePreview() == 0, "prepare before start failure");
        preview_factory.fail_start_fb = true;
        check(preview.startPreview() != 0, "propagate start failure");
        preview_factory.fail_start_fb = false;
        check(preview.startPreview() == hal::CONTROL_INVALID_STATE,
              "start failure must require release before retry");
        check(preview.releasePreview() == 0, "release after start failure");
        check(preview.preparePreview() == 0 && preview.startPreview() == 0,
              "start before stop failure");
        preview_factory.fail_stop_fb = true;
        check(preview.stopPreview() != 0, "propagate stop failure");
        preview_factory.events.clear();
        check(preview.startPreview() == hal::CONTROL_INVALID_STATE &&
                  preview_factory.events.empty(), "partial stop must not falsely report restart success");
        check(preview.releasePreview() != 0, "retain state while stop keeps failing");
        preview_factory.fail_stop_fb = false;
        check(preview.releasePreview() == 0, "retry release after stop failure");
    }

    camera_factory factory;
    sx_app::camera camera(factory);
    check(camera.start() == hal::CONTROL_INVALID_STATE, "start before init must fail");
    check(camera.init() == 0, "initialize preview");
    check(factory.events == std::vector<std::string>{"init sensor", "init isp", "connect sensor",
              "init scl", "connect isp", "init fb", "connect scl"},
          "initialize Sensor before ISP and bind after registration");
    factory.events.clear();
    check(camera.init() == 0 && factory.events.empty(), "init must be idempotent");
    check(camera.start() == 0, "start preview");
    check(factory.events == std::vector<std::string>{"start fb", "start scl", "start isp", "start sensor"},
          "start downstream first");
    factory.events.clear();
    check(camera.deinit() == 0, "deinit running camera");
    check(factory.events == std::vector<std::string>{"stop sensor", "stop isp", "stop scl", "stop fb",
              "disconnect scl", "disconnect isp", "disconnect sensor", "deinit fb",
              "deinit scl", "deinit isp", "deinit sensor"}, "cleanup must stop, disconnect and release downstream first");
    factory.events.clear();
    check(camera.deinit() == 0 && camera.stop() == 0 && factory.events.empty(), "empty cleanup is idempotent");
    factory.fail_isp = true;
    check(camera.init() != 0, "propagate ISP init failure");
    check(factory.events == std::vector<std::string>{"init sensor", "init isp", "deinit isp",
              "stop sensor", "deinit sensor"}, "release initialized Sensor after ISP init failure");
    check(camera.start() == hal::CONTROL_INVALID_STATE, "failed init must prevent start");
    factory.fail_isp = false;
    factory.fail_scl = true;
    factory.events.clear();
    check(camera.init() != 0, "propagate SCL init failure");
    check(factory.events == std::vector<std::string>{"init sensor", "init isp", "connect sensor",
              "init scl", "deinit scl", "stop sensor", "stop isp", "disconnect sensor",
              "deinit isp", "deinit sensor"}, "release upstream chain after SCL init failure");
    check(camera.start() == hal::CONTROL_INVALID_STATE, "failed SCL init must prevent start");
    factory.fail_scl = false;
    factory.fail_fb = true;
    factory.events.clear();
    check(camera.init() != 0, "propagate fb init failure");
    check(factory.events == std::vector<std::string>{"init sensor", "init isp", "connect sensor",
              "init scl", "connect isp", "init fb", "deinit fb", "stop sensor", "stop isp",
              "stop scl", "disconnect isp", "disconnect sensor", "deinit scl", "deinit isp",
              "deinit sensor"}, "release complete upstream chain after fb init failure");
    factory.fail_fb = false;
    check(camera.init() == 0 && camera.start() == 0 && camera.deinit() == 0,
          "camera must be reusable after cleanup");
    std::cout << "Camera lifecycle checks passed.\n";
    return 0;
}

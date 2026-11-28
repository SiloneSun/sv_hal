#include "app/camera/camera.h"
#include "hal/hal_node_factory.h"
#include "hal/hal_frame_sink.h"
#include <algorithm>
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

class camera_file final : public hal::hal_frame_sink {
public:
    camera_file(bool fail_init, bool fail_path, std::vector<std::string>& events, std::string& path)
        : m_fail_init(fail_init), m_fail_path(fail_path), m_events(events), m_path(path) {}
    std::int8_t init() override {
        m_events.push_back("init file");
        return m_fail_init ? hal::CONTROL_INVALID_STATE : hal::CONTROL_OK;
    }
    std::int8_t deinit() override { m_events.push_back("deinit file"); return 0; }
    std::int8_t start() override {
        m_events.push_back("start file");
        return m_path.empty() ? hal::CONTROL_INVALID_STATE : hal::CONTROL_OK;
    }
    std::int8_t stop() override { m_events.push_back("stop file"); return 0; }
    std::int32_t set_path(const std::string& path) override {
        m_events.push_back("set path file");
        if (m_fail_path) { return hal::CONTROL_INVALID_STATE; }
        m_path = path;
        return 0;
    }
private:
    bool m_fail_init;
    bool m_fail_path;
    std::vector<std::string>& m_events;
    std::string& m_path;
};

class camera_factory final : public hal::node_factory {
public:
    bool fail_isp = false;
    bool fail_scl = false;
    bool fail_file = false;
    bool fail_path = false;
    std::string path;
    std::vector<std::string> events;
    std::shared_ptr<hal::node> create_hal_adaptor(hal::HW_TYPE type) override {
        if (type == hal::HW_TYPE_SENSOR) { return std::make_shared<camera_node>("sensor", false, events); }
        if (type == hal::HW_TYPE_ISP) { return std::make_shared<camera_node>("isp", fail_isp, events); }
        if (type == hal::HW_TYPE_SCL) { return std::make_shared<camera_node>("scl", fail_scl, events); }
        if (type == hal::HW_TYPE_FRAME_SINK) {
            return std::make_shared<camera_file>(fail_file, fail_path, events, path);
        }
        return nullptr;
    }
};
}

int main()
{
    camera_factory factory;
    sx_app::camera camera(factory);
    check(camera.start() == hal::CONTROL_INVALID_STATE, "start before init must fail");
    check(camera.init() == 0, "initialize preview");
    check(factory.events == std::vector<std::string>{"init sensor", "init isp", "connect sensor",
              "init scl", "connect isp", "init file", "set path file", "connect scl"},
          "initialize Sensor before ISP and bind after registration");
    check(factory.path.find("capture_") == 0 &&
              factory.path.size() >= 12 &&
              factory.path.compare(factory.path.size() - 12, 12, "_170x304.yuv") == 0,
          "capture filename must use SCL output dimensions");
    factory.events.clear();
    check(camera.init() == 0 && factory.events.empty(), "init must be idempotent");
    check(camera.start() == 0, "start preview");
    check(factory.events == std::vector<std::string>{"start file", "start scl", "start isp", "start sensor"},
          "start downstream first");
    factory.events.clear();
    check(camera.deinit() == 0, "deinit running camera");
    check(factory.events == std::vector<std::string>{"stop sensor", "stop isp", "stop scl", "stop file",
              "disconnect scl", "disconnect isp", "disconnect sensor", "deinit file",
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
    factory.fail_file = true;
    factory.events.clear();
    check(camera.init() != 0, "propagate file init failure");
    check(factory.events == std::vector<std::string>{"init sensor", "init isp", "connect sensor",
              "init scl", "connect isp", "init file", "deinit file", "stop sensor", "stop isp",
              "stop scl", "disconnect isp", "disconnect sensor", "deinit scl", "deinit isp",
              "deinit sensor"}, "release complete upstream chain after file init failure");
    factory.fail_file = false;
    factory.fail_path = true;
    factory.events.clear();
    check(camera.init() != 0, "propagate file path failure");
    for (const auto* name : {"sensor", "isp", "scl", "file"}) {
        check(std::count(factory.events.begin(), factory.events.end(), std::string("deinit ") + name) == 1,
              "path failure must release every initialized node once");
    }
    check(camera.start() == hal::CONTROL_INVALID_STATE, "path failure must prevent start");
    factory.fail_path = false;
    check(camera.init() == 0 && camera.start() == 0 && camera.deinit() == 0,
          "camera must be reusable after cleanup");
    std::cout << "Camera lifecycle checks passed.\n";
    return 0;
}

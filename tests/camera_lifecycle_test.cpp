#include "app/camera/camera.h"
#include "app/camera/sensor_mode_selection.h"
#include "hal/hal_node_factory.h"
#include "hal/hal_linux_fb.h"
#include "hal/hal_scl.h"
#include "hal/hal_bitstream_sink.h"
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

class camera_sensor final : public hal::hal_sensor {
public:
    explicit camera_sensor(std::vector<std::string>& events) : hal_sensor(0, 1), m_events(events) {}
    std::int32_t get_supported_modes(std::vector<hal::sensor_mode>& modes) const override
    { modes = {{1920, 1080, 30, 1}, {3840, 2160, 30, 1}}; return 0; }
    std::int32_t set_mode(const hal::sensor_mode& mode) override
    { m_mode = mode; return 0; }
    std::int32_t get_mode(hal::sensor_mode& mode) const override { mode = m_mode; return 0; }
    std::int32_t set_exposure(std::uint32_t) override { return hal::CONTROL_UNSUPPORTED; }
    std::int32_t get_exposure(std::uint32_t&) override { return hal::CONTROL_UNSUPPORTED; }
    std::int8_t init() override {
        check(m_mode.width == 3840 && m_mode.height == 2160, "select mode before Sensor init");
        m_events.push_back("init sensor"); return 0;
    }
    std::int8_t deinit() override { m_events.push_back("deinit sensor"); return 0; }
    std::int8_t start() override { m_events.push_back("start sensor"); return 0; }
    std::int8_t stop() override { m_events.push_back("stop sensor"); return 0; }
protected:
    std::int8_t connect_next(hal::node&, std::uint32_t, std::uint32_t) override
    { m_events.push_back("connect sensor"); return 0; }
    std::int8_t disconnect_next(hal::node&, std::uint32_t, std::uint32_t) override
    { m_events.push_back("disconnect sensor"); return 0; }
private:
    std::vector<std::string>& m_events;
    hal::sensor_mode m_mode;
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

class camera_scl final : public hal::hal_scl {
public:
    camera_scl(bool fail, std::vector<std::string>& events)
        : hal_scl(1, 2), m_fail(fail), m_events(events) {}
    std::int8_t init() override { m_events.push_back("init scl"); return m_fail ? -4 : 0; }
    std::int8_t deinit() override { m_events.push_back("deinit scl"); return 0; }
    std::int8_t start() override { m_events.push_back("start scl"); return 0; }
    std::int8_t stop() override { m_events.push_back("stop scl"); return 0; }
    std::int32_t get_output_capabilities(std::uint32_t port,
                                        hal::scl_output_capabilities& info) const override {
        if (port != 1) { return -2; }
        info = {16, 3840, 16, 2160, 2, 2, true, true}; return 0;
    }
    std::int32_t get_output_config(std::uint32_t port, hal::scl_output_config& info) const override {
        if (port != 1) { return -2; }
        info = m_config; return 0;
    }
    std::int32_t set_output_config(std::uint32_t port, const hal::scl_output_config& info) override {
        if (port != 1) { return -2; }
        m_events.push_back("configure recording scl"); m_config = info; return 0;
    }
protected:
    std::int32_t get_output_media_info(std::uint32_t port, hal::media_info& info) const override {
        if (port != 1) { return -2; }
        info = {m_config.width, m_config.height, hal::pixel_format::NV12, 30, 1}; return 0;
    }
    std::int8_t connect_next(hal::node&, std::uint32_t, std::uint32_t) override
    { m_events.push_back("connect scl"); return 0; }
    std::int8_t disconnect_next(hal::node&, std::uint32_t, std::uint32_t) override
    { m_events.push_back("disconnect scl"); return 0; }
private:
    bool m_fail;
    std::vector<std::string>& m_events;
    hal::scl_output_config m_config{true, {}, 170, 304};
};

class camera_encoder final : public hal::hal_venc {
public:
    camera_encoder(bool fail, std::vector<std::string>& events)
        : hal_venc(1, 1), m_fail(fail), m_events(events) {}
    std::int32_t set_config(const hal::venc_config& config) override
    { update_config(config); return 0; }
    std::int8_t init() override { m_events.push_back("init venc"); return m_fail ? -4 : 0; }
    std::int8_t deinit() override { m_events.push_back("deinit venc"); return 0; }
    std::int8_t start() override { m_events.push_back("start venc"); return 0; }
    std::int8_t stop() override { m_events.push_back("stop venc"); return 0; }
protected:
    std::int8_t connect_next(hal::node&, std::uint32_t, std::uint32_t) override
    { m_events.push_back("connect venc"); return 0; }
    std::int8_t disconnect_next(hal::node&, std::uint32_t, std::uint32_t) override
    { m_events.push_back("disconnect venc"); return 0; }
private:
    bool m_fail;
    std::vector<std::string>& m_events;
};

class camera_file final : public hal::hal_bitstream_sink {
public:
    camera_file(bool fail, bool& fail_start, bool& fail_stop, std::string& path,
                std::vector<std::string>& events)
        : hal_bitstream_sink(1, 0), m_fail(fail), m_fail_start(fail_start),
          m_fail_stop(fail_stop), m_path(path), m_events(events) {}
    std::int32_t set_path(const std::string& path) override {
        if (m_open) { return hal::CONTROL_INVALID_STATE; }
        m_path = path; return 0;
    }
    std::int8_t init() override { m_events.push_back("init file"); return m_fail ? -4 : 0; }
    std::int8_t deinit() override {
        check(!m_open, "close file before deinit"); m_events.push_back("deinit file"); return 0;
    }
    std::int8_t start() override {
        m_events.push_back("start file");
        if (m_fail_start) { return -4; }
        check(!m_path.empty() && !m_open, "file start requires path and closed sink");
        m_open = true; return 0;
    }
    std::int8_t stop() override {
        m_events.push_back("stop file");
        if (m_fail_stop) { return -4; }
        m_open = false; return 0;
    }
private:
    bool m_fail;
    bool m_open = false;
    bool& m_fail_start;
    bool& m_fail_stop;
    std::string& m_path;
    std::vector<std::string>& m_events;
};

class camera_factory final : public hal::node_factory {
public:
    std::shared_ptr<camera_scl> last_scl;
    bool fail_isp = false;
    bool fail_venc = false;
    bool fail_file = false;
    bool fail_start_file = false;
    bool fail_stop_file = false;
    std::string recording_path;
    bool fail_scl = false;
    bool fail_fb = false;
    bool fail_start_fb = false;
    bool fail_stop_fb = false;
    std::vector<std::string> events;
    std::shared_ptr<hal::node> create_hal_adaptor(hal::HW_TYPE type) override {
        if (type == hal::HW_TYPE_SENSOR) { return std::make_shared<camera_sensor>(events); }
        if (type == hal::HW_TYPE_ISP) { return std::make_shared<camera_node>("isp", fail_isp, events); }
        if (type == hal::HW_TYPE_SCL) {
            last_scl = std::make_shared<camera_scl>(fail_scl, events);
            return last_scl;
        }
        if (type == hal::HW_TYPE_VENC) {
            return std::make_shared<camera_encoder>(fail_venc, events);
        }
        if (type == hal::HW_TYPE_BITSTREAM_SINK) {
            return std::make_shared<camera_file>(fail_file, fail_start_file, fail_stop_file,
                                                  recording_path, events);
        }
        if (type == hal::HW_TYPE_LINUX_FB) {
            return std::make_shared<camera_fb>(fail_fb, fail_start_fb, fail_stop_fb, events);
        }
        return nullptr;
    }
};
}

int main()
{
    const hal::sensor_mode target{3840, 2160, 30, 1};
    hal::sensor_mode selected;
    check(sx_app::select_sensor_mode({{1920, 1080, 30, 1}, {3840, 2160, 30000, 1001}},
          target, selected) == hal::CONTROL_UNSUPPORTED, "do not downgrade size or fps");
    check(sx_app::select_sensor_mode({{4096, 2160, 30, 1}, {7680, 4320, 30, 1},
          {3840, 2160, 60, 1}, {3840, 2160, 30000, 1000}}, target, selected) == 0 &&
          selected.width == 3840 && selected.fps_num == 30000,
          "rank aspect ratio then resolution then rational fps");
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
              "disconnect scl", "deinit fb", "disconnect isp", "deinit scl",
              "disconnect sensor", "deinit isp", "deinit sensor"}, "cleanup must stop, disconnect and release downstream first");
    factory.events.clear();
    check(camera.deinit() == 0 && camera.stop() == 0 && factory.events.empty(), "empty cleanup is idempotent");
    factory.fail_isp = true;
    check(camera.init() != 0, "propagate ISP init failure");
    check(factory.events == std::vector<std::string>{"init sensor", "init isp", "deinit isp",
              "deinit sensor"}, "release initialized Sensor after ISP init failure");
    check(camera.start() == hal::CONTROL_INVALID_STATE, "failed init must prevent start");
    factory.fail_isp = false;
    factory.fail_scl = true;
    factory.events.clear();
    check(camera.init() != 0, "propagate SCL init failure");
    check(factory.events == std::vector<std::string>{"init sensor", "init isp", "connect sensor",
              "init scl", "deinit scl", "disconnect sensor",
              "deinit isp", "deinit sensor"}, "release upstream chain after SCL init failure");
    check(camera.start() == hal::CONTROL_INVALID_STATE, "failed SCL init must prevent start");
    factory.fail_scl = false;
    factory.fail_fb = true;
    factory.events.clear();
    check(camera.init() != 0, "propagate fb init failure");
    check(factory.events == std::vector<std::string>{"init sensor", "init isp", "connect sensor",
              "init scl", "connect isp", "init fb", "deinit fb", "disconnect isp", "deinit scl",
              "disconnect sensor", "deinit isp",
              "deinit sensor"}, "release complete upstream chain after fb init failure");
    factory.fail_fb = false;
    check(camera.init() == 0 && camera.start() == 0 && camera.deinit() == 0,
          "camera must be reusable after cleanup");
    {
        camera_factory recording_factory;
        sx_app::camera recording(recording_factory);
        sx_app::recording_config config;
        check(recording.startRecording() == hal::CONTROL_INVALID_STATE, "record before prepare");
        auto invalid = config;
        invalid.encoder.fps_den = 0;
        check(recording.prepareRecording(invalid) == hal::CONTROL_INVALID_ARGUMENT &&
              recording_factory.events.empty(), "invalid config allocates no resources");
        check(recording.prepareRecording(config) == 0, "record without preview");
        check(recording_factory.recording_path.empty(), "prepare does not open recording file");
        recording_factory.events.clear();
        check(recording.prepareRecording(config) == 0 && recording_factory.events.empty(),
              "duplicate recording prepare is idempotent");
        check(recording.startRecording() == 0, "start recording");
        check(recording_factory.events == std::vector<std::string>{
            "start file", "start venc", "start scl", "start isp", "start sensor"},
            "recording starts consumer first");
        check(recording_factory.recording_path.find("/record_") != std::string::npos &&
              recording_factory.recording_path.substr(recording_factory.recording_path.size()-5) == ".h264",
              "recording path uses selected codec");
        check(recording.stopRecording() == 0 && recording.startRecording() == 0,
              "stop retains prepared resources (mock does not create real files)");
        check(recording.deinit() == 0, "deinit stops and releases recording-only camera");

        check(recording.preparePreview() == 0 && recording.startPreview() == 0,
              "start preview before preparing recording");
        recording_factory.events.clear();
        check(recording.prepareRecording(config) == 0, "prepare recording during preview");
        for (const auto& event : recording_factory.events) {
            check(event.find("start ") != 0 && event.find("stop ") != 0,
                  "recording prepare does not start nodes or interrupt preview");
        }
        recording_factory.events.clear();
        check(recording.startRecording() == 0 && recording_factory.events ==
              std::vector<std::string>{"start file", "start venc"},
              "dynamic recording starts only its new branch");
        recording_factory.events.clear();
        check(recording.stopRecording() == 0 && recording_factory.events ==
              std::vector<std::string>{"stop venc", "stop file"},
              "record stop keeps shared upstream and preview running");
        recording_factory.events.clear();
        check(recording.releaseRecording() == 0, "release recording during preview");
        for (const auto& event : recording_factory.events) {
            check(event != "stop sensor" && event != "stop isp" && event != "stop scl" &&
                  event != "stop fb" && event != "deinit scl",
                  "dynamic release preserves preview resources");
        }
        check(recording.deinit() == 0, "whole camera cleanup stops both before release");

        recording_factory.fail_venc = true;
        check(recording.preparePreview() == 0 && recording.startPreview() == 0,
              "preview running before recording failure");
        recording_factory.events.clear();
        check(recording.prepareRecording(config) != 0,
              "encoder init failure rolls back recording during preview");
        for (const auto& event : recording_factory.events) {
            check(event.find("stop ") != 0 && event != "deinit scl" && event != "deinit isp" &&
                  event != "deinit sensor", "failed recording prepare preserves active preview");
        }
        hal::scl_output_config restored;
        check(recording_factory.last_scl->get_output_config(1, restored) == 0 &&
              restored.width == 170 && restored.height == 304,
              "encoder init failure restores shared SCL port configuration");
        check(recording.startPreview() == 0 && recording.stopPreview() == 0,
              "recording rollback preserves preview");
        recording_factory.fail_venc = false;
        check(recording.prepareRecording(config) == 0, "retry failed prepare");
        recording_factory.fail_start_file = true;
        check(recording.startRecording() != 0, "file start failure propagated");
        recording_factory.fail_start_file = false;
        check(recording.startRecording() == hal::CONTROL_INVALID_STATE,
              "release required after start failure");
        check(recording.releaseRecording() == 0 && recording.prepareRecording(config) == 0 &&
              recording.startRecording() == 0, "release reprepare after failed start");
        recording_factory.fail_stop_file = true;
        check(recording.stopRecording() != 0, "file stop failure retained");
        recording_factory.fail_stop_file = false;
        check(recording.deinit() == 0, "retry cleanup after stop failure");
        recording_factory.fail_file = true;
        check(recording.prepareRecording(config) != 0, "file init failure rolls back complete chain");
        recording_factory.fail_file = false;
        config.encoder.codec = hal::video_codec::H265;
        check(recording.prepareRecording(config) == 0 && recording.startRecording() == 0 &&
              recording_factory.recording_path.substr(recording_factory.recording_path.size()-5) == ".h265",
              "app selects H265 without changing HAL");
        check(recording.deinit() == 0, "cleanup H265");
        config.encoder.codec = hal::video_codec::MJPEG;
        config.encoder.gop_frames = 0;
        check(recording.prepareRecording(config) == 0 && recording.startRecording() == 0 &&
              recording_factory.recording_path.substr(recording_factory.recording_path.size()-5) == ".mjpg",
              "MJPEG does not require GOP");
        check(recording.deinit() == 0, "cleanup MJPEG");
    }
    std::cout << "Camera lifecycle checks passed.\n";
    return 0;
}

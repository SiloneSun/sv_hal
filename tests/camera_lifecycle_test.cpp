#include "app/camera/camera_service.h"
#include "app/control/application_control.h"
#include "app/video/video_coordinator.h"
#include "app/video/uvc_service.h"
#include "app/video/uvc_stream_session.h"
#include "app/control/camera_controller.h"
#include "app/camera/sensor_mode_selection.h"
#include "hal/hal_node_factory.h"
#include "hal/hal_linux_fb.h"
#include "hal/hal_scl.h"
#include "hal/hal_bitstream_sink.h"
#include <cstdlib>
#include <algorithm>
#include <iostream>
#include <string>
#include <vector>
#include <thread>
#include <utility>
#include <stdexcept>
#include <functional>

namespace {
constexpr hal::node_id kPreviewSclId = 0;
constexpr hal::node_id kRecordingSclId = 1;
constexpr std::uint32_t kPreviewOutput = 1;
constexpr std::uint32_t kRecordingOutput = 0;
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
        : node(name == "sensor" ? 0 : 1, name == "isp" ? 2 : 1),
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
    std::int8_t connect_next(hal::node&, std::uint32_t out, std::uint32_t) override {
        m_events.push_back("connect " + m_name + (out == 0 ? "" : " output1")); return 0;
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
    { modes = {{1920, 1080, 30, 1}, {3840, 2160, 30, 1}, {1728, 3072, 30, 1}}; return 0; }
    unsigned mode_changes = 0;
    std::function<void()> before_mode_query;
    std::int32_t set_mode(const hal::sensor_mode& mode) override
    { ++mode_changes; m_mode = mode; return 0; }
    std::int32_t get_mode(hal::sensor_mode& mode) const override
    { if (before_mode_query) { before_mode_query(); } mode = m_mode; return 0; }
    std::int32_t set_exposure(std::uint32_t) override { return hal::CONTROL_UNSUPPORTED; }
    std::int32_t get_exposure(std::uint32_t&) override { return hal::CONTROL_UNSUPPORTED; }
    std::int8_t init() override {
        check((m_mode.width == 3840 && m_mode.height == 2160) ||
              (m_mode.width == 1728 && m_mode.height == 3072), "select mode before Sensor init");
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
    hal::display_rotation presentation = hal::display_rotation::ROTATION_0;
    int presentation_status = hal::CONTROL_OK;
    std::int32_t set_presentation_rotation(hal::display_rotation value) override {
        if (presentation_status == hal::CONTROL_OK) { presentation = value; }
        return presentation_status;
    }
    mutable unsigned rotation_queries = 0;
    bool change_rotation_on_confirmation = false;
    std::int32_t rotation_status = hal::CONTROL_UNSUPPORTED;
    hal::display_rotation rotation = hal::display_rotation::ROTATION_0;
    std::int32_t size_status = hal::CONTROL_UNSUPPORTED;
    hal::display_size recommended_size{170, 320};
    std::int32_t get_recommended_input_size(hal::display_size& value) const override {
        if (size_status == hal::CONTROL_OK) { value = recommended_size; }
        return size_status;
    }
    std::int32_t get_rotation(hal::display_rotation& value) const override {
        ++rotation_queries;
        if (rotation_status == hal::CONTROL_OK) {
            value = change_rotation_on_confirmation && rotation_queries > 1
                ? hal::display_rotation::ROTATION_0 : rotation;
        }
        return rotation_status;
    }
    camera_fb(bool fail, bool& fail_start, bool& fail_stop, bool& fail_deinit, std::vector<std::string>& events)
        : hal_linux_fb(1, 0), m_fail(fail), m_fail_start(fail_start),
          m_fail_stop(fail_stop), m_fail_deinit(fail_deinit), m_events(events) {}
    std::int8_t init() override {
        m_events.push_back("init fb");
        return m_fail ? hal::CONTROL_INVALID_STATE : hal::CONTROL_OK;
    }
    std::int8_t deinit() override { m_events.push_back("deinit fb"); return m_fail_deinit ? hal::CONTROL_INVALID_STATE : 0; }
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
    bool& m_fail_deinit;
    std::vector<std::string>& m_events;
};

class camera_scl final : public hal::hal_scl {
public:
    bool fail_next_config = false;
    std::shared_ptr<camera_sensor> source;
    camera_scl(hal::node_id id, bool fail, std::vector<std::string>& events)
        : hal_scl(1, id == kPreviewSclId ? 2 : 1), m_fail(fail), m_events(events),
          m_id(id), m_name(id == kPreviewSclId ? "scl" : "recording scl") {}
    std::int8_t init() override { m_events.push_back("init " + m_name); return m_fail ? -4 : 0; }
    std::int8_t deinit() override { m_events.push_back("deinit " + m_name); return 0; }
    std::int8_t start() override { m_events.push_back("start " + m_name); return 0; }
    std::int8_t stop() override { m_events.push_back("stop " + m_name); return 0; }
    std::int32_t get_output_capabilities(std::uint32_t port,
                                        hal::scl_output_capabilities& info) const override {
        if (port >= (m_id == kPreviewSclId ? 2u : 1u)) { return -2; }
        info = {16, m_id == kPreviewSclId && port == kPreviewOutput ? 1920u : 3840u,
                16, m_id == kPreviewSclId && port == kPreviewOutput ? 1080u : 2160u, 2, 2, true, true}; return 0;
    }
    std::int32_t get_output_config(std::uint32_t port, hal::scl_output_config& info) const override {
        if (port >= (m_id == kPreviewSclId ? 2u : 1u)) { return -2; }
        info = m_config[port]; return 0;
    }
    std::int32_t set_output_config(std::uint32_t port, const hal::scl_output_config& info) override {
        if (port >= (m_id == kPreviewSclId ? 2u : 1u)) { return -2; }
        hal::scl_output_capabilities limits;
        get_output_capabilities(port, limits);
        if (info.width < limits.min_width || info.width > limits.max_width ||
            info.height < limits.min_height || info.height > limits.max_height) {
            return hal::CONTROL_UNSUPPORTED;
        }
        m_events.push_back(m_id == kPreviewSclId ? "configure preview scl" : "configure recording scl");
        m_config[port] = info;
        if (fail_next_config) { fail_next_config = false; return hal::CONTROL_INVALID_STATE; }
        return 0;
    }
protected:
    std::int32_t get_input_media_info(std::uint32_t port, hal::media_info& info) const override {
        if (port != 0 || !source) { return hal::CONTROL_INVALID_STATE; }
        hal::sensor_mode mode;
        const auto status = source->get_mode(mode);
        if (status != 0) { return status; }
        info = {mode.width, mode.height, hal::pixel_format::NV12, mode.fps_num, mode.fps_den};
        return hal::CONTROL_OK;
    }
    std::int32_t get_output_media_info(std::uint32_t port, hal::media_info& info) const override {
        if (port >= (m_id == kPreviewSclId ? 2u : 1u)) { return -2; }
        info = {m_config[port].width, m_config[port].height, hal::pixel_format::NV12, 30, 1}; return 0;
    }
    std::int8_t connect_next(hal::node&, std::uint32_t, std::uint32_t) override
    { m_events.push_back("connect " + m_name); return 0; }
    std::int8_t disconnect_next(hal::node&, std::uint32_t, std::uint32_t) override
    { m_events.push_back("disconnect " + m_name); return 0; }
private:
    bool m_fail;
    std::vector<std::string>& m_events;
    hal::node_id m_id;
    std::string m_name;
    hal::scl_output_config m_config[2]{{true, {}, 3840, 2160}, {true, {}, 3840, 2160}};
};

class camera_encoder final : public hal::hal_venc {
public:
    bool fail_next_config = false;
    bool support_mjpeg = false;
    std::int32_t get_supported_profiles(std::vector<hal::venc_profile>& profiles) const override {
        profiles = {{hal::video_codec::H264, 3840, 2160, 30, 1, 83886080},
                    {hal::video_codec::H264, 1920, 1080, 30, 1, 31457280},
                    {hal::video_codec::H264, 1080, 1920, 30, 1, 31457280}};
        if (support_mjpeg) { profiles.push_back({hal::video_codec::MJPEG, 1920, 1080, 30, 1, 180000000}); }
        return hal::CONTROL_OK;
    }
    camera_encoder(bool fail, std::vector<std::string>& events)
        : hal_venc(1, 1), m_fail(fail), m_events(events) {}
    std::int32_t set_config(const hal::venc_config& config) override
    {
        if (fail_next_config) { fail_next_config = false; return hal::CONTROL_UNSUPPORTED; }
        update_config(config); return 0;
    }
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
                std::vector<std::string>& events, bool& fail_deinit)
        : hal_bitstream_sink(1, 0), m_fail(fail), m_fail_start(fail_start),
          m_fail_stop(fail_stop), m_path(path), m_events(events), m_fail_deinit(fail_deinit) {}
    std::int32_t set_path(const std::string& path) override {
        if (m_open) { return hal::CONTROL_INVALID_STATE; }
        m_path = path; return 0;
    }
    std::int8_t init() override { m_events.push_back("init file"); return m_fail ? -4 : 0; }
    std::int8_t deinit() override {
        check(!m_open, "close file before deinit"); m_events.push_back("deinit file");
        return m_fail_deinit ? hal::CONTROL_INVALID_STATE : hal::CONTROL_OK;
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
    bool& m_fail_deinit;
};

class camera_uvc_sink final : public hal::hal_uvc_sink {
public:
    camera_uvc_sink(unsigned& failures, bool& start_failure, bool& stop_failure,
                    bool& release_failure, std::vector<std::string>& events, std::function<void()>& on_start)
        : m_failures(failures), m_start_failure(start_failure), m_stop_failure(stop_failure),
          m_release_failure(release_failure), m_events(events), m_on_start(on_start) {}
    std::int32_t set_config(const hal::uvc_stream_config& config) override {
        m_events.push_back("configure uvc");
        return config.codec == hal::video_codec::H264 || config.codec == hal::video_codec::MJPEG
            ? hal::CONTROL_OK : hal::CONTROL_UNSUPPORTED;
    }
    std::int8_t init() override {
        m_events.push_back("init uvc");
        if (m_failures) { --m_failures; return hal::CONTROL_IO_ERROR; }
        return hal::CONTROL_OK;
    }
    std::int8_t start() override {
        m_events.push_back("start uvc");
        if (m_on_start) { m_on_start(); }
        return m_start_failure ? hal::CONTROL_IO_ERROR : hal::CONTROL_OK;
    }
    std::int8_t stop() override {
        m_events.push_back("stop uvc");
        return m_stop_failure ? hal::CONTROL_IO_ERROR : hal::CONTROL_OK;
    }
    std::int8_t deinit() override {
        m_events.push_back("deinit uvc");
        return m_release_failure ? hal::CONTROL_IO_ERROR : hal::CONTROL_OK;
    }
private:
    unsigned& m_failures;
    bool& m_start_failure;
    bool& m_stop_failure;
    bool& m_release_failure;
    std::vector<std::string>& m_events;
    std::function<void()>& m_on_start;
};

class camera_factory final : public hal::node_factory {
public:
    bool support_uvc = false;
    unsigned fail_uvc_init = 0;
    bool fail_uvc_start = false, fail_uvc_stop = false, fail_uvc_release = false;
    std::function<void()> on_uvc_start;
    std::shared_ptr<camera_encoder> last_encoder;
    std::shared_ptr<camera_sensor> last_sensor;
    std::shared_ptr<camera_fb> last_fb;
    bool fail_next_fb = false;
    unsigned display_creations = 0;
    bool support_display_size = false;
    hal::display_rotation initial_rotation = hal::display_rotation::ROTATION_0;
    bool fail_deinit_fb = false;
    bool change_rotation_on_confirmation = false;
    std::shared_ptr<camera_scl> last_scl;
    std::shared_ptr<camera_scl> last_recording_scl;
    hal::scl_output_config initial_recording_output{true, {}, 3840, 2160};
    bool fail_isp = false;
    std::int32_t creation_status = hal::CONTROL_OK;
    bool fail_venc = false;
    unsigned encoder_creations = 0, throw_on_encoder_creation = 0;
    bool fail_file = false;
    bool fail_deinit_file = false;
    bool fail_start_file = false;
    bool fail_stop_file = false;
    std::string recording_path;
    bool fail_scl = false;
    bool fail_fb = false;
    bool fail_start_fb = false;
    bool fail_stop_fb = false;
    std::vector<std::string> events;
    std::int32_t query_node_support(hal::HW_TYPE type, hal::node_id id) const override {
        if (type == hal::HW_TYPE_UVC_SINK) {
            return support_uvc && id == hal::kDefaultNodeId ? hal::CONTROL_OK : hal::CONTROL_UNSUPPORTED;
        }
        if (type == hal::HW_TYPE_SCL && id == kRecordingSclId) { return hal::CONTROL_OK; }
        if (id != hal::kDefaultNodeId) { return hal::CONTROL_UNSUPPORTED; }
        switch (type) {
        case hal::HW_TYPE_SENSOR: case hal::HW_TYPE_ISP: case hal::HW_TYPE_SCL:
        case hal::HW_TYPE_VENC: case hal::HW_TYPE_BITSTREAM_SINK: case hal::HW_TYPE_LINUX_FB:
            return hal::CONTROL_OK;
        default: return hal::CONTROL_UNSUPPORTED;
        }
    }
protected:
    hal::node_creation_result create_node(hal::HW_TYPE type, hal::node_id id) override {
        if (creation_status != hal::CONTROL_OK) { return {creation_status, nullptr}; }
        if (type == hal::HW_TYPE_SENSOR) {
            last_sensor = std::make_shared<camera_sensor>(events);
            return {hal::CONTROL_OK, last_sensor};
        }
        if (type == hal::HW_TYPE_ISP) { return {hal::CONTROL_OK, std::make_shared<camera_node>("isp", fail_isp, events)}; }
        if (type == hal::HW_TYPE_SCL) {
            auto scl = std::make_shared<camera_scl>(id, fail_scl, events);
            scl->source = last_sensor;
            if (id == kPreviewSclId) { last_scl = scl; }
            else {
                last_recording_scl = scl;
                scl->set_output_config(kRecordingOutput, initial_recording_output);
            }
            return {hal::CONTROL_OK, scl};
        }
        if (type == hal::HW_TYPE_VENC) {
            if (++encoder_creations == throw_on_encoder_creation) { throw std::runtime_error("injected encoder creation"); }
            last_encoder = std::make_shared<camera_encoder>(fail_venc, events);
            last_encoder->support_mjpeg = support_uvc;
            return {hal::CONTROL_OK, last_encoder};
        }
        if (type == hal::HW_TYPE_UVC_SINK) {
            return {hal::CONTROL_OK, std::make_shared<camera_uvc_sink>(fail_uvc_init,
                fail_uvc_start, fail_uvc_stop, fail_uvc_release, events, on_uvc_start)};
        }
        if (type == hal::HW_TYPE_BITSTREAM_SINK) {
            return {hal::CONTROL_OK, std::make_shared<camera_file>(fail_file, fail_start_file, fail_stop_file,
                                                  recording_path, events, fail_deinit_file)};
        }
        if (type == hal::HW_TYPE_LINUX_FB) {
            ++display_creations;
            last_fb = std::make_shared<camera_fb>(fail_fb || fail_next_fb, fail_start_fb, fail_stop_fb, fail_deinit_fb, events);
            fail_next_fb = false;
            last_fb->change_rotation_on_confirmation = change_rotation_on_confirmation;
            if (support_display_size) {
                last_fb->size_status = hal::CONTROL_OK;
                last_fb->rotation_status = hal::CONTROL_OK;
                last_fb->rotation = initial_rotation;
                last_fb->recommended_size = initial_rotation == hal::display_rotation::ROTATION_90
                    ? hal::display_size{320,170} : hal::display_size{170,320};
            }
            return {hal::CONTROL_OK, last_fb};
        }
        return {hal::CONTROL_UNSUPPORTED, nullptr};
    }
};
}

namespace {
// P1: App拥有pipeline，camera退出后其他feature和待重试清理仍可使用它。
void test_app_owned_pipeline()
{
    {
        camera_factory factory;
        hal::pipeline pipeline(factory.create_pipeline_backend());
        sx_app::camera_service camera_service(factory, pipeline);
        sx_app::uvc_service camera_uvc(factory, pipeline);
        sx_app::video_coordinator camera(camera_service, camera_uvc, pipeline);
        check(!pipeline.is_initialized() && camera.preparePreview() == hal::CONTROL_INVALID_STATE,
              "camera cannot initialize the App-owned pipeline implicitly");
        check(factory.events.empty(), "uninitialized pipeline must reject before creating nodes");
        check(pipeline.init() == 0 && camera.preparePreview() == 0 && camera.startPreview() == 0,
              "App initializes pipeline before camera prepares resources");
        check(camera.deinit() == 0 && pipeline.is_initialized(), "camera deinit leaves shared pipeline initialized");
        check(camera.preparePreview() == 0 && camera.deinit() == 0, "same borrowed pipeline supports repeated camera use");
        check(pipeline.deinit() == 0 && !pipeline.is_initialized(), "only App deinitializes pipeline");
        check(camera.prepareRecording(sx_app::recording_request{}) == hal::CONTROL_INVALID_STATE,
              "camera cannot reopen pipeline after App deinitializes it");
    }
    {
        camera_factory factory;
        hal::pipeline pipeline(factory.create_pipeline_backend());
        check(pipeline.init() == 0, "initialize shared graph");
        const auto independent = std::make_shared<camera_node>("independent", false, factory.events);
        check(pipeline.prepare_feature("independent", [&](hal::pipeline::resource_request& request) {
            return request.acquire_node("independent", [independent] { return independent; });
        }) == 0 && pipeline.start_feature("independent") == 0, "start another owner's feature");
        {
            sx_app::camera_service camera_service(factory, pipeline);
            sx_app::uvc_service camera_uvc(factory, pipeline);
            sx_app::video_coordinator camera(camera_service, camera_uvc, pipeline);
            check(camera.preparePreview() == 0 && camera.startPreview() == 0 && camera.deinit() == 0,
                  "camera cleans up only its features");
        }
        check(pipeline.is_initialized() && pipeline.get_feature_status("independent").running,
              "camera destruction must not stop/deinit another feature");
        check(std::find(factory.events.begin(), factory.events.end(), "stop independent") == factory.events.end(),
              "no hidden whole-graph stop on camera cleanup");
        check(pipeline.release_feature("independent") == 0 && pipeline.deinit() == 0,
              "App releases remaining feature then closes graph");
    }
    // 覆盖初始配置恢复，以及方向重配替换后的恢复回调；两者均须脱离camera寿命。
    for (const bool reconfigured : {false, true}) {
        camera_factory factory;
        factory.support_display_size = reconfigured;
        factory.initial_rotation = hal::display_rotation::ROTATION_90;
        hal::pipeline pipeline(factory.create_pipeline_backend());
        check(pipeline.init() == 0, "initialize recovery graph");
        {
            sx_app::camera_service camera_service(factory, pipeline);
            sx_app::uvc_service camera_uvc(factory, pipeline);
            sx_app::video_coordinator camera(camera_service, camera_uvc, pipeline);
            check(camera.preparePreview() == 0 && camera.startPreview() == 0, "prepare callback lifetime fixture");
            if (reconfigured) {
                factory.last_fb->rotation_status = hal::CONTROL_OK;
                factory.last_fb->rotation = hal::display_rotation::ROTATION_0;
                factory.last_fb->recommended_size = {170, 320};
                const auto changes = factory.last_sensor->mode_changes;
                check(camera.pollDisplayRotation() == 0 && factory.last_sensor->mode_changes > changes,
                      "update persistent cleanup after source reconfiguration");
            }
            factory.fail_deinit_fb = true; // 保留尚未执行的SCL配置恢复，直到camera已经析构。
        }
        check(pipeline.get_feature_status("preview").exists && pipeline.is_initialized(),
              "failed camera destructor preserves retained feature for App retry");
        factory.fail_deinit_fb = false;
        check(pipeline.release_feature("preview") == 0 && pipeline.deinit() == 0,
              "App retries retained SCL cleanup after camera destruction without dangling this");
    }
    return;
}
}

namespace {
hal::preview_request preview_intent()
{
    return {{3840, 2160, 30, 1}, {true, {}, 170, 304}, false};
}
void test_pipeline_preview_preparation()
{
    {
        camera_factory factory;
        factory.support_display_size = true;
        factory.initial_rotation = hal::display_rotation::ROTATION_90;
        hal::pipeline pipeline;
        hal::preview_preparation preparation;
        check(pipeline.resolve_preview(factory, preview_intent(), preparation) == hal::CONTROL_INVALID_STATE &&
              !preparation.valid() && factory.events.empty(), "resolve requires initialized graph");
        check(pipeline.init() == 0 && pipeline.resolve_preview(factory, preview_intent(), preparation) == 0,
              "pipeline resolves high-level preview intent");
        check(preparation.valid() && preparation.source().width == 3840 && factory.events.empty() &&
              !pipeline.get_feature_status("preview").exists, "resolve queries but never initializes or reserves media nodes");
        const auto display = factory.last_fb;
        check(factory.display_creations == 1, "resolve creates exactly one query display");
        check(pipeline.resolve_preview(factory, preview_intent(), preparation) == hal::CONTROL_INVALID_STATE &&
              preparation.valid(), "resolve does not overwrite a live preparation context");
        hal::preview_preparation moved(std::move(preparation));
        check(!preparation.valid() && moved.valid(), "preparation is move-only");
        hal::preview_result result;
        check(pipeline.prepare_preview(std::move(moved), result) == 0 && !moved.valid(), "prepare consumes context once");
        check(factory.display_creations == 1 && pipeline.get_node(hal::HW_TYPE_LINUX_FB, 0) == display,
              "pipeline reuses the same queried display for initialization");
        check(result.output.width == 302 && result.output.height == 170 &&
              pipeline.get_feature_status("preview").prepared && !pipeline.get_feature_status("preview").running,
              "pipeline computes aligned aspect fit and prepares without streaming");
        check(pipeline.prepare_preview(std::move(moved), result) == hal::CONTROL_INVALID_STATE,
              "consumed context cannot replay a preparation");
        check(pipeline.release_feature("preview") == 0 && pipeline.deinit() == 0, "direct preview cleanup");
    }
    {
        camera_factory factory;
        hal::pipeline owner, other;
        check(owner.init() == 0 && other.init() == 0, "initialize context ownership fixtures");
        hal::preview_preparation preparation;
        check(owner.resolve_preview(factory, preview_intent(), preparation) == 0, "resolve context for owner");
        hal::preview_result result; result.output.width = 123;
        check(other.prepare_preview(std::move(preparation), result) == hal::CONTROL_INVALID_STATE &&
              !preparation.valid() && result.output.width == 123 && factory.events.empty(),
              "another pipeline rejects context without publishing results or creating nodes");
        check(owner.resolve_preview(factory, preview_intent(), preparation) == 0, "resolve same-thread-only fixture");
        int status = 0;
        std::thread wrong_thread([&] { status = owner.prepare_preview(std::move(preparation), result); });
        wrong_thread.join();
        check(status == hal::CONTROL_INVALID_STATE && !preparation.valid() && factory.events.empty(),
              "prepare rejects cross-thread context use");
        auto request = preview_intent(); request.preserve_source = true;
        check(owner.resolve_preview(factory, request, preparation) == hal::CONTROL_INVALID_STATE && !preparation.valid(),
              "preserve source cannot fabricate an absent sensor");
    }
    {
        camera_factory factory;
        hal::pipeline pipeline;
        check(pipeline.init() == 0, "initialize stale source fixture");
        sx_app::camera_service camera_service(factory, pipeline);
        sx_app::uvc_service camera_uvc(factory, pipeline);
        sx_app::video_coordinator camera(camera_service, camera_uvc, pipeline);
        hal::preview_preparation preparation;
        check(pipeline.resolve_preview(factory, preview_intent(), preparation) == 0, "resolve with no source");
        check(camera.prepareRecording(sx_app::recording_request{}) == 0, "another feature creates source after resolve");
        const auto sensor = factory.last_sensor;
        const auto encoder = factory.last_encoder;
        hal::preview_result result; result.output.width = 123;
        check(pipeline.prepare_preview(std::move(preparation), result) == hal::CONTROL_WOULD_BLOCK &&
              result.output.width == 123 && !pipeline.get_feature_status("preview").exists,
              "stale source observation fails and rolls back only empty preview feature");
        check(factory.last_sensor == sensor && factory.last_encoder == encoder && camera.getStatus().recording_prepared,
              "stale preview preparation leaves old recording intact");
        check(camera.deinit() == 0, "stale source fixture cleanup");
    }
    {
        camera_factory factory;
        hal::pipeline pipeline;
        check(pipeline.init() == 0, "initialize preserved source fixture");
        sx_app::camera_service camera_service(factory, pipeline);
        sx_app::uvc_service camera_uvc(factory, pipeline);
        sx_app::video_coordinator camera(camera_service, camera_uvc, pipeline);
        check(camera.prepareRecording(sx_app::recording_request{}) == 0, "prepare preserved source");
        factory.support_display_size = true; // 竖屏建议不能改变已准备的横向源。
        const auto before = camera.getStatus().sensor.value();
        auto request = preview_intent(); request.preserve_source = true;
        hal::preview_preparation preparation;
        check(pipeline.resolve_preview(factory, request, preparation) == 0 &&
              preparation.source().width == before.width, "preserve source ignores display-driven sensor selection");
        const auto display = factory.last_fb;
        check(display->rotation_queries == 0, "preserve source matches prior no-orientation-query prepare behavior");
        check(factory.last_sensor->set_mode({4096, 3072, 30, 1}) == 0, "simulate stale preserved source mode");
        hal::preview_result result;
        check(pipeline.prepare_preview(std::move(preparation), result) == hal::CONTROL_WOULD_BLOCK,
              "preserved source mode change is rejected even if it covers old dimensions");
        check(factory.last_sensor->set_mode(before) == 0 &&
              pipeline.resolve_preview(factory, request, preparation) == 0 &&
              pipeline.prepare_preview(std::move(preparation), result) == 0,
              "fresh preserved source context prepares preview without switching sensor");
        check(result.source.width == before.width && result.source.height == before.height &&
              result.output.width == 170 && result.output.height == 94,
              "portrait display fits landscape source instead of stretching it");
        check(pipeline.release_feature("preview") == 0 && camera.deinit() == 0, "preserved source fixture cleanup");
    }
    for (const bool deferred_cleanup : {false, true}) {
        camera_factory factory;
        factory.fail_fb = true;
        factory.fail_deinit_fb = deferred_cleanup;
        hal::pipeline pipeline;
        check(pipeline.init() == 0, "initialize late failure fixture");
        hal::preview_preparation preparation;
        check(pipeline.resolve_preview(factory, preview_intent(), preparation) == 0, "resolve late failure fixture");
        hal::preview_result result; result.output.width = 123;
        check(pipeline.prepare_preview(std::move(preparation), result) != 0 && !preparation.valid() &&
              result.output.width == 123, "display init failure preserves caller result and consumes context");
        check(pipeline.get_feature_status("preview").exists == deferred_cleanup,
              "failed cleanup retains feature rather than pretending resources were released");
        factory.fail_fb = factory.fail_deinit_fb = false;
        check(pipeline.release_feature("preview") == 0 && pipeline.deinit() == 0,
              "late failure cleanup can retry after preparation context is gone");
    }
    {
        camera_factory factory;
        factory.support_display_size = true;
        factory.initial_rotation = hal::display_rotation::ROTATION_90;
        factory.change_rotation_on_confirmation = true;
        hal::pipeline pipeline;
        check(pipeline.init() == 0, "initialize direction change fixture");
        hal::preview_preparation preparation;
        check(pipeline.resolve_preview(factory, preview_intent(), preparation) == 0, "resolve observed direction");
        hal::preview_result result;
        check(pipeline.prepare_preview(std::move(preparation), result) == hal::CONTROL_WOULD_BLOCK &&
              !pipeline.get_feature_status("preview").exists && factory.display_creations == 1,
              "second direction query detects rotation and rolls back without recreating display");
    }
    return;
}
}

namespace {
hal::recording_pipeline_request recording_intent()
{
    hal::recording_pipeline_request request;
    request.initial_source = {3840, 2160, 30, 1};
    request.selection = hal::video_encode_request{};
    return request;
}
void test_pipeline_recording_preparation()
{
    {
        camera_factory factory;
        hal::pipeline graph;
        hal::recording_preparation context;
        check(graph.resolve_recording(factory, recording_intent(), context) == hal::CONTROL_INVALID_STATE &&
              !context.valid() && factory.events.empty(), "recording resolution needs initialized pipeline");
        check(graph.init() == 0 && graph.resolve_recording(factory, recording_intent(), context) == 0,
              "pipeline resolves recording intent");
        check(context.valid() && context.source().width == 3840 && !context.previous_source() &&
              factory.events.empty() && !graph.get_feature_status("recording").exists,
              "recording resolution initializes no nodes and reserves no feature");
        check(graph.resolve_recording(factory, recording_intent(), context) == hal::CONTROL_INVALID_STATE &&
              context.valid(), "recording resolution never replaces a live context");
        hal::recording_preparation moved(std::move(context));
        hal::recording_pipeline_result result;
        check(!context.valid() && graph.prepare_recording(std::move(moved), result) == 0 && !moved.valid(),
              "recording preparation consumes move-only context");
        check(result.encoder.width == 3840 && result.encoder.height == 2160 &&
              result.encoder.bitrate_bps == 83886080 && result.release_output.width == 3840 &&
              graph.get_feature_status("recording").prepared && !graph.get_feature_status("recording").running &&
              factory.recording_path.empty(), "pipeline selects encoding and prepares without opening recording file");
        check(graph.prepare_recording(std::move(moved), result) == hal::CONTROL_INVALID_STATE,
              "recording context cannot be replayed");
        check(graph.release_feature("recording") == 0 && graph.deinit() == 0, "direct recording cleanup");
    }
    {
        camera_factory factory;
        hal::pipeline owner, other;
        check(owner.init() == 0 && other.init() == 0, "recording context ownership fixtures");
        hal::recording_preparation context;
        hal::recording_pipeline_result result; result.encoder.width = 123;
        check(owner.resolve_recording(factory, recording_intent(), context) == 0 &&
              other.prepare_recording(std::move(context), result) == hal::CONTROL_INVALID_STATE &&
              !context.valid() && result.encoder.width == 123 && factory.events.empty(),
              "recording context rejects other graph without publishing result");
        check(owner.resolve_recording(factory, recording_intent(), context) == 0, "resolve recording thread fixture");
        int status = 0;
        std::thread wrong_thread([&] { status = owner.prepare_recording(std::move(context), result); return; });
        wrong_thread.join();
        check(status == hal::CONTROL_INVALID_STATE && !context.valid() && factory.events.empty(),
              "recording context rejects another thread");
    }
    {
        camera_factory factory;
        hal::pipeline graph;
        check(graph.init() == 0, "exact recording fixture");
        auto request = recording_intent();
        request.selection->size_selection = hal::video_size_selection::explicit_size;
        request.selection->encoder.width = 1280; request.selection->encoder.height = 720;
        hal::recording_preparation context;
        check(graph.resolve_recording(factory, request, context) == hal::CONTROL_UNSUPPORTED && !context.valid(),
              "intent entry rejects size absent from recommended profile list");
        request.selection.reset();
        request.encoder = sx_app::recording_config{}.encoder;
        request.encoder.width = 1280; request.encoder.height = 720;
        request.source_override = hal::sensor_mode{3840, 2160, 30, 1};
        hal::recording_pipeline_result result;
        check(graph.resolve_recording(factory, request, context) == 0 &&
              graph.prepare_recording(std::move(context), result) == 0 && result.encoder.width == 1280 &&
              result.source.width == 3840, "exact rollback config keeps source override without profile-list filtering");
        check(graph.release_feature("recording") == 0, "exact recording cleanup");
    }
    {
        camera_factory factory;
        hal::pipeline graph;
        check(graph.init() == 0, "recording stale-source fixture");
        hal::recording_preparation context;
        check(graph.resolve_recording(factory, recording_intent(), context) == 0, "resolve recording before source exists");
        hal::preview_preparation preview;
        hal::preview_result preview_result;
        check(graph.resolve_preview(factory, preview_intent(), preview) == 0 &&
              graph.prepare_preview(std::move(preview), preview_result) == 0 && graph.start_feature("preview") == 0,
              "another feature creates source before recording prepare");
        const auto source = graph.get_node(hal::HW_TYPE_SENSOR, 0);
        factory.events.clear();
        hal::recording_pipeline_result result; result.encoder.width = 123;
        check(graph.prepare_recording(std::move(context), result) == hal::CONTROL_WOULD_BLOCK &&
              result.encoder.width == 123 && factory.events.empty() &&
              graph.get_feature_status("preview").running && graph.get_node(hal::HW_TYPE_SENSOR, 0) == source,
              "stale recording context preserves running preview and source");
        check(graph.release_feature("preview") == 0, "stale recording cleanup");
    }
    for (const bool encoder_failure : {false, true}) {
        camera_factory factory;
        hal::pipeline graph;
        check(graph.init() == 0, "recording late-failure fixture");
        sx_app::camera_service camera_service(factory, graph);
        sx_app::uvc_service camera_uvc(factory, graph);
        sx_app::video_coordinator camera(camera_service, camera_uvc, graph);
        check(camera.preparePreview() == 0 && camera.startPreview() == 0, "running preview before recording failure");
        const auto source = graph.get_node(hal::HW_TYPE_SENSOR, 0);
        hal::recording_preparation context;
        check(graph.resolve_recording(factory, recording_intent(), context) == 0, "resolve late recording failure");
        factory.fail_venc = encoder_failure; factory.fail_file = !encoder_failure;
        hal::recording_pipeline_result result; result.encoder.width = 123;
        check(graph.prepare_recording(std::move(context), result) != 0 && !context.valid() &&
              result.encoder.width == 123 && !graph.get_feature_status("recording").exists &&
              graph.get_feature_status("preview").running && graph.get_node(hal::HW_TYPE_SENSOR, 0) == source,
              "late encoder or sink failure cleans only recording and preserves result");
        check(camera.deinit() == 0, "recording late-failure preview cleanup");
    }
    {
        camera_factory factory;
        hal::pipeline graph;
        check(graph.init() == 0, "deferred recording cleanup fixture");
        {
            hal::recording_preparation context;
            check(graph.resolve_recording(factory, recording_intent(), context) == 0, "resolve deferred recording fixture");
            factory.fail_file = factory.fail_deinit_file = true;
            hal::recording_pipeline_result result;
            check(graph.prepare_recording(std::move(context), result) != 0 &&
                  graph.get_feature_status("recording").exists, "failed recording cleanup retains resource ownership");
        }
        factory.fail_file = factory.fail_deinit_file = false;
        check(graph.release_feature("recording") == 0 && graph.deinit() == 0,
              "recording restore callback works after preparation context destruction");
    }
    {
        camera_factory factory;
        factory.support_display_size = true;
        factory.initial_rotation = hal::display_rotation::ROTATION_90;
        hal::pipeline graph;
        check(graph.init() == 0, "recording late-direction fixture");
        sx_app::camera_service camera_service(factory, graph);
        sx_app::uvc_service camera_uvc(factory, graph);
        sx_app::video_coordinator camera(camera_service, camera_uvc, graph);
        check(camera.preparePreview() == 0, "landscape preview before recording resolution");
        hal::recording_preparation context;
        check(graph.resolve_recording(factory, recording_intent(), context) == 0, "resolve landscape recording");
        factory.last_fb->rotation = hal::display_rotation::ROTATION_0;
        hal::recording_pipeline_result result; result.encoder.width = 123;
        check(graph.prepare_recording(std::move(context), result) != 0 && result.encoder.width == 123 &&
              !graph.get_feature_status("recording").exists && graph.get_feature_status("preview").prepared,
              "recording selection rechecks display direction after upstream connection");
        check(camera.deinit() == 0, "late recording direction cleanup");
    }
    {
        camera_factory factory;
        factory.support_display_size = true;
        hal::pipeline graph;
        check(graph.init() == 0, "recording exception recovery fixture");
        sx_app::camera_service camera_service(factory, graph);
        sx_app::uvc_service camera_uvc(factory, graph);
        sx_app::video_coordinator camera(camera_service, camera_uvc, graph);
        check(camera.preparePreview() == 0 && camera.startPreview() == 0, "portrait preview before recording exception");
        const auto source = factory.last_sensor;
        factory.last_fb->rotation = hal::display_rotation::ROTATION_90;
        factory.last_fb->recommended_size = {320, 170};
        // 首次为早期能力查询，第二次为SCL绑定后的规格选择，第三次才创建实际编码节点。
        factory.throw_on_encoder_creation = factory.encoder_creations + 3;
        check(camera.prepareRecording(sx_app::recording_request{}) == hal::CONTROL_INVALID_STATE &&
              !camera.getStatus().recording_prepared && !graph.get_feature_status("recording").exists &&
              graph.get_feature_status("preview").running, "late preparation exception cannot publish default success");
        hal::sensor_mode mode;
        check(source->get_mode(mode) == 0 && mode.width == 1728 &&
              !camera.getStatus().source_restore_pending,
              "exception restores pre-coordination portrait sensor and clears recovery snapshot");
        check(camera.deinit() == 0, "recording exception recovery cleanup");
    }
    return;
}
}

namespace {
void test_pipeline_uvc_stream_preparation()
{
    const hal::uvc_stream_config h264{hal::video_codec::H264, 1920, 1080, 30, 1};
    {
        camera_factory factory;
        factory.support_uvc = true;
        hal::pipeline graph;
        hal::uvc_stream_preparation context;
        check(graph.resolve_uvc_stream(factory, h264, context) == hal::CONTROL_INVALID_STATE &&
              !context.valid() && factory.events.empty(), "UVC media resolve requires initialized graph");
        check(graph.init() == 0, "initialize UVC resolve fixture");
        auto invalid = h264; invalid.codec = hal::video_codec::H265;
        check(graph.resolve_uvc_stream(factory, invalid, context) == hal::CONTROL_INVALID_ARGUMENT &&
              !context.valid() && factory.events.empty(), "invalid UVC format rejected before factory calls");
        auto unsupported = h264; unsupported.width = 1280; unsupported.height = 720;
        check(graph.resolve_uvc_stream(factory, unsupported, context) == hal::CONTROL_UNSUPPORTED &&
              !context.valid() && !graph.get_feature_status("uvc").exists,
              "UVC resolve never substitutes another size for unsupported host request");
        factory.events.clear();
        check(graph.resolve_uvc_stream(factory, h264, context) == 0 && context.valid() &&
              context.source().width == 3840 && factory.events == std::vector<std::string>{"configure uvc"} &&
              !graph.get_feature_status("uvc").exists && !graph.get_node(hal::HW_TYPE_SENSOR, 0),
              "UVC resolve validates sink and selects source without initializing or reserving media nodes");
        check(graph.resolve_uvc_stream(factory, h264, context) == hal::CONTROL_INVALID_STATE && context.valid(),
              "UVC resolve cannot replace live context");
        hal::uvc_stream_preparation moved(std::move(context));
        hal::uvc_stream_pipeline_result result;
        check(!context.valid() && graph.prepare_uvc_stream(std::move(moved), result) == 0 && !moved.valid(),
              "UVC media prepare consumes move-only context");
        check(result.source.width == 3840 && result.encoder.width == 1920 && result.encoder.height == 1080 &&
              result.encoder.bitrate_bps == 31457280 && graph.get_feature_status("uvc").prepared &&
              !graph.get_feature_status("uvc").running && factory.recording_path.empty(),
              "UVC source may be larger but negotiated encoder size stays unchanged and prepare never streams");
        check(graph.prepare_uvc_stream(std::move(moved), result) == hal::CONTROL_INVALID_STATE,
              "consumed UVC context cannot replay");
        check(graph.release_feature("uvc") == 0 && graph.deinit() == 0, "direct UVC media cleanup");
    }
    {
        camera_factory factory;
        factory.support_uvc = true;
        hal::pipeline owner, other;
        check(owner.init() == 0 && other.init() == 0, "initialize UVC context ownership fixtures");
        hal::uvc_stream_preparation context;
        hal::uvc_stream_pipeline_result result; result.encoder.width = 123;
        check(owner.resolve_uvc_stream(factory, h264, context) == 0, "resolve owner UVC context");
        factory.events.clear();
        check(other.prepare_uvc_stream(std::move(context), result) == hal::CONTROL_INVALID_STATE &&
              !context.valid() && result.encoder.width == 123 && factory.events.empty(),
              "UVC context rejects another graph without touching caller output");
        check(owner.resolve_uvc_stream(factory, h264, context) == 0, "resolve UVC thread fixture");
        factory.events.clear();
        int status = 0;
        std::thread wrong_thread([&] { status = owner.prepare_uvc_stream(std::move(context), result); return; });
        wrong_thread.join();
        check(status == hal::CONTROL_INVALID_STATE && !context.valid() && factory.events.empty(),
              "UVC context rejects another thread without initializing nodes");
    }
    {
        camera_factory factory;
        hal::pipeline graph;
        check(graph.init() == 0, "initialize unsupported UVC preflight fixture");
        sx_app::camera_service camera_service(factory, graph);
        sx_app::uvc_service camera_uvc(factory, graph);
        sx_app::video_coordinator camera(camera_service, camera_uvc, graph);
        check(camera.prepareRecording(sx_app::recording_request{}) == 0, "recording preheat before unsupported UVC query");
        const auto source = graph.get_node(hal::HW_TYPE_SENSOR, 0);
        hal::uvc_stream_preparation context;
        factory.events.clear();
        check(graph.resolve_uvc_stream(factory, h264, context) == hal::CONTROL_UNSUPPORTED &&
              !context.valid() && factory.events.empty() && graph.get_feature_status("recording").prepared &&
              graph.get_node(hal::HW_TYPE_SENSOR, 0) == source,
              "unsupported UVC sink fails preflight without disposing recording preheat");
        check(camera.deinit() == 0, "unsupported UVC preflight cleanup");
    }
    {
        camera_factory factory;
        factory.support_uvc = true;
        hal::pipeline graph;
        check(graph.init() == 0, "initialize UVC recording coordination fixture");
        sx_app::camera_service camera_service(factory, graph);
        sx_app::uvc_service camera_uvc(factory, graph);
        sx_app::video_coordinator camera(camera_service, camera_uvc, graph);
        check(camera.prepareRecording(sx_app::recording_request{}) == 0, "recording preheat without preview");
        const auto source = graph.get_node(hal::HW_TYPE_SENSOR, 0);
        hal::uvc_stream_preparation context;
        hal::uvc_stream_pipeline_result result; result.encoder.width = 123;
        check(graph.resolve_uvc_stream(factory, h264, context) == 0, "preflight can inspect recording-owned source");
        factory.events.clear();
        check(graph.prepare_uvc_stream(std::move(context), result) == hal::CONTROL_RESOURCE_BUSY &&
              result.encoder.width == 123 && factory.events.empty() && graph.get_feature_status("recording").prepared,
              "UVC pipeline prepare requires App to withdraw recording before sharing encoder branch");
        check(graph.resolve_uvc_stream(factory, h264, context) == 0 && camera.releaseRecording() == 0 &&
              !graph.get_node(hal::HW_TYPE_SENSOR, 0), "normal preheat withdrawal may remove source after preflight");
        check(graph.prepare_uvc_stream(std::move(context), result) == 0 &&
              graph.get_node(hal::HW_TYPE_SENSOR, 0) != source && result.encoder.width == 1920,
              "UVC can create selected source after legitimate recording-only withdrawal");
        check(graph.release_feature("uvc") == 0 && camera.deinit() == 0, "recording-only takeover fixture cleanup");
    }
    {
        camera_factory factory;
        factory.support_uvc = true;
        hal::pipeline graph;
        check(graph.init() == 0, "initialize UVC stale source fixture");
        sx_app::camera_service camera_service(factory, graph);
        sx_app::uvc_service camera_uvc(factory, graph);
        sx_app::video_coordinator camera(camera_service, camera_uvc, graph);
        hal::uvc_stream_preparation context;
        hal::uvc_stream_pipeline_result result; result.encoder.width = 123;
        check(graph.resolve_uvc_stream(factory, h264, context) == 0 && camera.preparePreview() == 0,
              "another feature creates source after UVC preflight");
        factory.events.clear();
        check(graph.prepare_uvc_stream(std::move(context), result) == hal::CONTROL_WOULD_BLOCK &&
              result.encoder.width == 123 && factory.events.empty() && graph.get_feature_status("preview").prepared,
              "UVC rejects source appearing after resolve without changing preview");
        check(graph.resolve_uvc_stream(factory, h264, context) == 0 && camera.releasePreview() == 0 &&
              camera.preparePreview() == 0, "replace observed UVC source with new preview source");
        factory.events.clear();
        check(graph.prepare_uvc_stream(std::move(context), result) == hal::CONTROL_WOULD_BLOCK &&
              result.encoder.width == 123 && factory.events.empty(), "UVC rejects replaced source identity");
        check(camera.deinit() == 0, "UVC stale source fixture cleanup");
    }
    for (const auto codec : {hal::video_codec::H264, hal::video_codec::MJPEG}) {
        camera_factory factory;
        factory.support_uvc = true;
        hal::pipeline graph;
        check(graph.init() == 0, "initialize shared preview UVC fixture");
        sx_app::camera_service camera_service(factory, graph);
        sx_app::uvc_service camera_uvc(factory, graph);
        sx_app::video_coordinator camera(camera_service, camera_uvc, graph);
        check(camera.preparePreview() == 0 && camera.startPreview() == 0, "running preview before UVC media prepare");
        const auto source = graph.get_node(hal::HW_TYPE_SENSOR, 0);
        auto config = h264; config.codec = codec;
        hal::uvc_stream_preparation context;
        hal::uvc_stream_pipeline_result result;
        check(graph.resolve_uvc_stream(factory, config, context) == 0 &&
              graph.prepare_uvc_stream(std::move(context), result) == 0 && result.encoder.codec == codec &&
              result.encoder.width == config.width && result.encoder.height == config.height &&
              graph.start_feature("uvc") == 0, "UVC prepares and runs negotiated codec beside preview");
        factory.events.clear();
        check(graph.release_feature("uvc") == 0 && graph.get_feature_status("preview").running &&
              graph.get_node(hal::HW_TYPE_SENSOR, 0) == source &&
              std::find(factory.events.begin(), factory.events.end(), "stop sensor") == factory.events.end(),
              "releasing UVC leaves shared preview source running");
        check(camera.deinit() == 0, "shared preview UVC fixture cleanup");
    }
    {
        camera_factory factory;
        factory.support_uvc = true; factory.support_display_size = true;
        factory.initial_rotation = hal::display_rotation::ROTATION_90;
        hal::pipeline graph;
        check(graph.init() == 0, "initialize portrait UVC host selection fixture");
        const hal::uvc_stream_config portrait{hal::video_codec::H264, 1080, 1920, 60, 2};
        hal::uvc_stream_preparation context;
        hal::uvc_stream_pipeline_result result;
        check(graph.resolve_uvc_stream(factory, portrait, context) == 0 && context.source().width == 1728 &&
              context.source().height == 3072 && factory.display_creations == 0,
              "portrait UVC request selects same-aspect source independently of landscape display");
        check(graph.prepare_uvc_stream(std::move(context), result) == 0 && result.encoder.width == 1080 &&
              result.encoder.height == 1920 && result.encoder.fps_num == 60 && result.encoder.fps_den == 2,
              "UVC prepare preserves host portrait dimensions and equivalent rational frame rate");
        check(graph.release_feature("uvc") == 0, "portrait UVC host selection cleanup");
    }
    {
        camera_factory factory;
        factory.support_uvc = true;
        hal::pipeline graph;
        check(graph.init() == 0, "initialize UVC incompatible input fixture");
        sx_app::camera_service camera_service(factory, graph);
        sx_app::uvc_service camera_uvc(factory, graph);
        sx_app::video_coordinator camera(camera_service, camera_uvc, graph);
        check(camera.preparePreview() == 0, "preview source before UVC ratio check");
        hal::uvc_stream_preparation context;
        check(graph.resolve_uvc_stream(factory, h264, context) == 0, "resolve UVC input ratio fixture");
        const auto source = factory.last_sensor;
        hal::sensor_mode baseline;
        check(source->get_mode(baseline) == 0 && source->set_mode({4096, 3072, 30, 1}) == 0,
              "simulate source with enough pixels but incompatible aspect ratio");
        hal::uvc_stream_pipeline_result result; result.encoder.width = 123;
        check(graph.prepare_uvc_stream(std::move(context), result) == hal::CONTROL_UNSUPPORTED &&
              result.encoder.width == 123 && !graph.get_feature_status("uvc").exists &&
              graph.get_feature_status("preview").prepared,
              "UVC rejects actual SCL input ratio mismatch instead of stretching or cropping host stream");
        check(source->set_mode(baseline) == 0 && camera.deinit() == 0, "UVC input ratio fixture cleanup");
    }
    for (const bool encoder_failure : {false, true}) {
        camera_factory factory;
        factory.support_uvc = true;
        hal::pipeline graph;
        check(graph.init() == 0, "initialize UVC late failure fixture");
        sx_app::camera_service camera_service(factory, graph);
        sx_app::uvc_service camera_uvc(factory, graph);
        sx_app::video_coordinator camera(camera_service, camera_uvc, graph);
        check(camera.preparePreview() == 0 && camera.startPreview() == 0, "running preview before UVC failure");
        const auto source = graph.get_node(hal::HW_TYPE_SENSOR, 0);
        hal::uvc_stream_preparation context;
        check(graph.resolve_uvc_stream(factory, h264, context) == 0, "preflight before late UVC failure");
        factory.fail_venc = encoder_failure; factory.fail_uvc_init = encoder_failure ? 0 : 1;
        hal::uvc_stream_pipeline_result result; result.encoder.width = 123;
        check(graph.prepare_uvc_stream(std::move(context), result) != 0 && !context.valid() &&
              result.encoder.width == 123 && !graph.get_feature_status("uvc").exists &&
              graph.get_feature_status("preview").running && graph.get_node(hal::HW_TYPE_SENSOR, 0) == source,
              "late UVC encoder/sink failure preserves result and independent preview");
        check(camera.deinit() == 0, "UVC late failure fixture cleanup");
    }
    {
        camera_factory factory;
        factory.support_uvc = true;
        hal::pipeline graph;
        check(graph.init() == 0, "initialize deferred UVC cleanup fixture");
        {
            hal::uvc_stream_preparation context;
            check(graph.resolve_uvc_stream(factory, h264, context) == 0, "resolve deferred UVC cleanup");
            factory.fail_uvc_init = 1; factory.fail_uvc_release = true;
            hal::uvc_stream_pipeline_result result; result.encoder.width = 123;
            check(graph.prepare_uvc_stream(std::move(context), result) == hal::CONTROL_IO_ERROR &&
                  result.encoder.width == 123 && graph.get_feature_status("uvc").exists,
                  "failed UVC cleanup retains feature and does not publish partial result");
        }
        factory.fail_uvc_release = false;
        check(graph.release_feature("uvc") == 0 && graph.deinit() == 0,
              "UVC SCL restore survives preparation context destruction");
    }
    return;
}
}

namespace {
void prepare_video_reconfiguration_fixture(camera_factory& factory, hal::pipeline& graph,
    hal::preview_result& preview, hal::recording_pipeline_result* recording = nullptr)
{
    factory.support_display_size = true;
    factory.initial_rotation = hal::display_rotation::ROTATION_90;
    check(graph.init() == 0, "initialize video reconfiguration fixture");
    hal::preview_preparation context;
    check(graph.resolve_preview(factory, preview_intent(), context) == 0 &&
          graph.prepare_preview(std::move(context), preview) == 0 && graph.start_feature("preview") == 0,
          "prepare and start direct preview reconfiguration fixture");
    if (recording) {
        hal::recording_preparation recording_context;
        check(graph.resolve_recording(factory, recording_intent(), recording_context) == 0 &&
              graph.prepare_recording(std::move(recording_context), *recording) == 0,
              "prepare recording preheat for joint video reconfiguration");
    }
    return;
}
hal::video_reconfiguration_request portrait_reconfiguration(const hal::preview_result& preview,
    const hal::recording_pipeline_result* recording = nullptr)
{
    hal::video_reconfiguration_request request;
    request.source = {1728, 3072, 30, 1};
    request.preview = hal::preview_reconfiguration_request{{true, {}, 170, 302}, preview.release_output};
    if (recording) {
        hal::recording_reconfiguration_request intent;
        intent.current = recording->encoder;
        intent.selection = hal::video_encode_request{};
        intent.release_output = recording->release_output;
        request.recording = intent;
    }
    return request;
}
void test_pipeline_video_reconfiguration()
{
    {
        hal::pipeline graph;
        const auto not_ready = graph.reconfigure_video({});
        check(not_ready.status == hal::CONTROL_INVALID_STATE && !not_ready.execution_attempted && !not_ready.encoder,
              "video reconfiguration requires initialized graph and never publishes incomplete configuration");
        check(graph.init() == 0, "initialize invalid video demand fixture");
        const auto invalid = graph.reconfigure_video({});
        check(invalid.status == hal::CONTROL_INVALID_ARGUMENT && !invalid.execution_attempted && !invalid.encoder,
              "empty video demand rejected before transaction");
    }
    {
        camera_factory factory;
        hal::pipeline graph;
        hal::preview_result preview;
        prepare_video_reconfiguration_fixture(factory, graph, preview);
        const auto source = factory.last_sensor;
        const auto scl = factory.last_scl;
        const auto display = factory.last_fb;
        const auto result = graph.reconfigure_video(portrait_reconfiguration(preview));
        hal::sensor_mode mode;
        hal::scl_output_config output;
        check(result.status == 0 && result.execution_attempted && !result.encoder &&
              source->get_mode(mode) == 0 && mode.width == 1728 && mode.height == 3072 &&
              scl->get_output_config(kPreviewOutput, output) == 0 && output.width == 170 && output.height == 302 &&
              graph.get_feature_status("preview").running && graph.get_node(hal::HW_TYPE_SENSOR, 0) == source &&
              graph.get_node(hal::HW_TYPE_LINUX_FB, 0) == display,
              "pipeline reconfigures preview source/output and restores prior running state on same objects");
        check(graph.release_feature("preview") == 0 && graph.deinit() == 0, "preview-only reconfiguration cleanup");
    }
    {
        camera_factory factory;
        hal::pipeline graph;
        hal::preview_result preview;
        hal::recording_pipeline_result recording;
        prepare_video_reconfiguration_fixture(factory, graph, preview, &recording);
        const auto source = factory.last_sensor;
        const auto encoder = graph.get_node(hal::HW_TYPE_VENC, 0);
        const auto result = graph.reconfigure_video(portrait_reconfiguration(preview, &recording));
        check(result.status == 0 && result.execution_attempted && result.encoder &&
              result.encoder->width == 1080 && result.encoder->height == 1920 &&
              result.encoder->bitrate_bps == 31457280 && graph.get_feature_status("preview").running &&
              graph.get_feature_status("recording").prepared && !graph.get_feature_status("recording").running &&
              graph.get_node(hal::HW_TYPE_SENSOR, 0) == source && graph.get_node(hal::HW_TYPE_VENC, 0) == encoder &&
              factory.recording_path.empty(), "joint video reconfiguration retains preheat ownership without starting recording");
        check(graph.release_feature("recording") == 0 && graph.get_feature_status("preview").running &&
              graph.release_feature("preview") == 0, "joint video reconfiguration independent cleanup");
    }
    {
        camera_factory factory;
        hal::pipeline graph;
        hal::preview_result preview;
        hal::recording_pipeline_result recording;
        prepare_video_reconfiguration_fixture(factory, graph, preview, &recording);
        auto request = portrait_reconfiguration(preview, &recording);
        request.recording->selection->size_selection = hal::video_size_selection::explicit_size;
        request.recording->selection->encoder.width = 1920;
        request.recording->selection->encoder.height = 1080;
        factory.events.clear();
        const auto result = graph.reconfigure_video(request);
        check(result.status == hal::CONTROL_INVALID_ARGUMENT && !result.execution_attempted && !result.encoder &&
              factory.events.empty() && graph.get_feature_status("preview").running,
              "incompatible recording intent fails before any media stop or automatic-recovery barrier");
        factory.events.clear();
        const auto missing_participant = graph.reconfigure_video(portrait_reconfiguration(preview));
        check(missing_participant.status == hal::CONTROL_RESOURCE_BUSY && missing_participant.execution_attempted &&
              !missing_participant.encoder && factory.events.empty() && graph.get_feature_status("preview").running,
              "video transaction retains existing shared-feature participation check before touching hardware");
        check(graph.release_feature("recording") == 0 && graph.release_feature("preview") == 0,
              "video reconfiguration preflight fixture cleanup");
    }
    {
        camera_factory factory;
        hal::pipeline graph;
        hal::preview_result preview;
        hal::recording_pipeline_result recording;
        prepare_video_reconfiguration_fixture(factory, graph, preview, &recording);
        const auto source = factory.last_sensor;
        factory.last_encoder->fail_next_config = true;
        const auto result = graph.reconfigure_video(portrait_reconfiguration(preview, &recording));
        hal::sensor_mode mode;
        hal::venc_config config;
        check(result.status != 0 && result.execution_attempted && !result.encoder &&
              graph.reconfiguration_status() == 0 && source->get_mode(mode) == 0 && mode.width == 3840 &&
              factory.last_encoder->get_config(config) == 0 && config.width == recording.encoder.width &&
              graph.get_feature_status("preview").running && graph.get_feature_status("recording").prepared,
              "late encoder reconfiguration failure restores source/configuration and publishes no target result");
        check(graph.release_feature("recording") == 0 && graph.release_feature("preview") == 0,
              "late video reconfiguration failure cleanup");
    }
    {
        camera_factory factory;
        hal::pipeline graph;
        hal::preview_result preview;
        prepare_video_reconfiguration_fixture(factory, graph, preview);
        factory.fail_stop_fb = true;
        const auto failed = graph.reconfigure_video(portrait_reconfiguration(preview));
        check(failed.status != 0 && failed.execution_attempted && !failed.encoder && graph.reconfiguration_status() != 0,
              "video reconfiguration retains callbacks when stopping or rollback cannot complete");
        factory.fail_stop_fb = false;
        check(graph.retry_reconfiguration() == 0 && graph.get_feature_status("preview").running &&
              graph.release_feature("preview") == 0, "retained video recovery callbacks work after call returns");
    }
    {
        camera_factory factory;
        hal::pipeline graph;
        hal::preview_result preview;
        prepare_video_reconfiguration_fixture(factory, graph, preview);
        unsigned queries = 0;
        factory.last_sensor->before_mode_query = [&] {
            check(graph.get_feature_status("preview").prepared, "video demand query can inspect graph without deadlock");
            check(graph.stop_feature("preview") == hal::CONTROL_WOULD_BLOCK,
                  "video demand keeps control ownership during unlocked device query");
            ++queries;
            return;
        };
        const auto result = graph.reconfigure_video(portrait_reconfiguration(preview));
        factory.last_sensor->before_mode_query = {};
        check(result.status == 0 && queries > 0 && graph.get_feature_status("preview").running,
              "video demand queries release state mutex while keeping competing controls blocked");
        check(graph.release_feature("preview") == 0, "video demand query reentry fixture cleanup");
    }
    {
        camera_factory factory;
        hal::pipeline graph;
        hal::preview_result preview;
        hal::recording_pipeline_result recording;
        prepare_video_reconfiguration_fixture(factory, graph, preview, &recording);
        auto request = portrait_reconfiguration(preview, &recording);
        request.source = preview.source;
        request.preview->output = preview.output;
        auto exact = recording.encoder; exact.width = 1280; exact.height = 720;
        request.recording->exact_encoder = exact;
        request.recording->exact_output = hal::scl_output_config{true, {}, 1280, 720};
        const auto restored = graph.reconfigure_video(request);
        check(restored.status == 0 && restored.encoder && restored.encoder->width == 1280,
              "exact recording snapshot bypasses recommended profile-list filtering");
        request.recording->current = *restored.encoder;
        request.recording->selection.reset();
        request.recording->exact_encoder.reset(); request.recording->exact_output.reset();
        const auto unchanged = graph.reconfigure_video(request);
        check(unchanged.status == 0 && unchanged.encoder && unchanged.encoder->width == 1280 &&
              unchanged.encoder->height == 720, "display-only reconfiguration preserves old exact off-list encoding");
        check(graph.release_feature("recording") == 0 && graph.release_feature("preview") == 0,
              "legacy exact reconfiguration fixture cleanup");
    }
    {
        camera_factory factory;
        hal::pipeline graph;
        check(graph.init() == 0, "initialize recording-only reconfiguration fixture");
        hal::recording_preparation context;
        hal::recording_pipeline_result recording;
        check(graph.resolve_recording(factory, recording_intent(), context) == 0 &&
              graph.prepare_recording(std::move(context), recording) == 0, "recording-only preheat");
        auto request = portrait_reconfiguration({}, &recording); request.preview.reset();
        const auto changed = graph.reconfigure_video(request);
        check(changed.status == 0 && changed.encoder && changed.encoder->width == 1080 &&
              !graph.get_feature_status("preview").exists && graph.get_feature_status("recording").prepared,
              "recording-only source reconfiguration does not invent preview ownership");
        request.source = recording.source;
        request.recording->current = *changed.encoder;
        request.recording->exact_encoder = recording.encoder;
        request.recording->exact_output = hal::scl_output_config{true, {}, 3840, 2160};
        const auto restored = graph.reconfigure_video(request);
        check(restored.status == 0 && restored.encoder && restored.encoder->width == 3840 &&
              graph.release_feature("recording") == 0, "exact snapshot restores recording-only source and output");
    }
    return;
}
}

namespace {
void test_uvc_stream_session_extraction()
{
    const hal::uvc_stream_config config{hal::video_codec::H264, 1920, 1080, 30, 1};
    {
        camera_factory factory;
        factory.support_uvc = true;
        hal::pipeline graph;
        sx_app::uvc_stream_session stream(factory, graph);
        check(factory.events.empty(), "constructing UVC media session performs no hardware operations");
        hal::uvc_stream_preparation context;
        check(stream.resolve(config, context) == hal::CONTROL_INVALID_STATE && !context.valid(),
              "UVC media component does not initialize caller-owned pipeline implicitly");
        check(graph.init() == 0 && stream.resolve(config, context) == 0, "resolve independent UVC media session");
        auto state = stream.status();
        check(!state.resources_ready && !state.resources_present && !state.running && !state.config,
              "UVC media resolution does not publish prepared state or reserve resources");
        check(stream.prepare(std::move(context)) == 0, "prepare UVC media independently of camera/USB service");
        state = stream.status();
        check(state.resources_ready && state.resources_present && !state.running && !state.cleanup_required &&
              state.config && hal::same_uvc_config(*state.config, config) && factory.recording_path.empty(),
              "UVC session exposes negotiated stream but prepare does not start or create recording file");
        check(stream.request_keyframe() == hal::CONTROL_INVALID_STATE && stream.start() == 0 && stream.status().running,
              "UVC session starts only prepared media and guards keyframe while stopped");
        factory.fail_uvc_stop = true;
        check(stream.release_resources() != 0 && stream.status().resources_present,
              "UVC session retains pipeline ownership after stop failure");
        factory.fail_uvc_stop = false;
        check(stream.release_resources() == 0 && !stream.status().resources_present && !stream.status().running &&
              !stream.status().resources_ready && stream.status().config.has_value(),
              "resource release keeps logical config cache until coordinator completes cross-business recovery");
        check(graph.deinit() == 0, "independent UVC media session cleanup");
    }
    {
        camera_factory factory;
        factory.support_uvc = true;
        hal::pipeline graph;
        check(graph.init() == 0, "initialize UVC session late-prepare failure fixture");
        sx_app::uvc_stream_session stream(factory, graph);
        hal::uvc_stream_preparation context;
        check(stream.resolve(config, context) == 0, "resolve before independent UVC late failure");
        factory.fail_uvc_init = 1; factory.fail_uvc_release = true;
        check(stream.prepare(std::move(context)) == hal::CONTROL_IO_ERROR, "inject independent UVC sink init failure");
        const auto state = stream.status();
        check(!state.resources_ready && state.resources_present && state.cleanup_required && !state.config &&
              state.cleanup_status != hal::CONTROL_OK, "UVC component distinguishes failed preparation from retained resources");
        factory.fail_uvc_release = false;
        check(stream.release_resources() == 0 && !stream.status().resources_present && graph.deinit() == 0,
              "independent media cleanup retry needs no camera object");
    }
    {
        camera_factory factory;
        factory.support_uvc = true;
        hal::pipeline graph;
        check(graph.init() == 0, "initialize retained session cleanup fixture");
        {
            sx_app::uvc_stream_session stream(factory, graph);
            hal::uvc_stream_preparation context;
            check(stream.resolve(config, context) == 0, "resolve retained session cleanup fixture");
            factory.fail_uvc_init = 1; factory.fail_uvc_release = true;
            check(stream.prepare(std::move(context)) != 0 && graph.get_feature_status("uvc").exists,
                  "retain failed media feature until explicit cleanup can succeed");
        }
        factory.fail_uvc_release = false;
        check(graph.release_feature("uvc") == 0 && graph.deinit() == 0,
              "pipeline cleanup callbacks survive UVC media component destruction");
    }
    {
        camera_factory factory;
        factory.support_uvc = true;
        hal::pipeline graph;
        check(graph.init() == 0, "initialize compatibility coordinator recovery fixture");
        sx_app::camera_service camera_service(factory, graph);
        sx_app::uvc_service camera_uvc(factory, graph);
        sx_app::video_coordinator camera(camera_service, camera_uvc, graph);
        check(camera.prepareRecording(sx_app::recording_request{}) == 0, "recording preheat before coordinated start failure");
        factory.fail_uvc_start = true;
        factory.on_uvc_start = [&] { factory.fail_file = true; return; };
        check(camera.startUvc(config) == hal::CONTROL_IO_ERROR, "UVC actual start fails before preheat restoration failure");
        const auto pending = camera.getStatus();
        check(pending.uvc_restore_pending && !pending.uvc_resources_present && !pending.uvc_stream_resources_ready &&
              pending.uvc && hal::same_uvc_config(*pending.uvc, config) && !pending.recording_prepared &&
              camera.prepareRecording(sx_app::recording_request{}) == hal::CONTROL_RESOURCE_BUSY,
              "coordinator preserves cached stream config and recovery barrier after media release but failed recording restore");
        factory.fail_file = factory.fail_uvc_start = false;
        factory.on_uvc_start = {};
        check(camera.stopUvc() == 0 && camera.getStatus().recording_prepared &&
              !camera.getStatus().uvc_restore_pending && !camera.getStatus().uvc && camera.deinit() == 0,
              "coordinator retries original preheat restoration then clears logical UVC cache at original transaction point");
    }
    return;
}
}

namespace {
struct protocol_probe {
    bool app_alive = false, callbacks_finished = true, prepared = false;
    unsigned creations = 0, preparations = 0, releases = 0, aborts = 0, app_queries = 0;
    bool destroyed_after_app = false;
};
class composition_app final : public sx_app::application_control {
public:
    explicit composition_app(protocol_probe& probe) : m_probe(probe) { m_probe.app_alive = true; }
    ~composition_app() override { m_probe.app_alive = false; }
    sx_app::submission submit(const sx_app::camera_command&) override { check(m_probe.app_alive, "live App for protocol submit"); return {}; }
    sx_app::test_submission submit(const sx_app::start_test_command&) override { return {}; }
    bool submit(const sx_app::stop_test_command&) override { return false; }
    sx_app::gimbal_command_reply submit(const sx_app::gimbal_command&) override { return {}; }
    std::optional<sx_app::camera_result> query_camera_command_result(std::uint64_t) const override { return {}; }
    sx_app::camera_control_snapshot query_camera_status() const override {
        check(m_probe.app_alive, "protocol cannot query destroyed App"); ++m_probe.app_queries; return {};
    }
    std::optional<sx_app::test_snapshot> query_test_status() const override { return {}; }
    sx_app::gimbal_snapshot query_gimbal_status() const override { return {}; }
private:
    protocol_probe& m_probe;
};
class composition_usb final : public hal::uvc_device {
public:
    explicit composition_usb(protocol_probe& probe) : probe(probe) {}
    int prepare(hal::uvc_event_handler&, const std::string&) override { return hal::CONTROL_UNSUPPORTED; }
    int preparation_status() const override { return hal::CONTROL_INVALID_STATE; }
    void request_release() override { return; }
    int release() override { return hal::CONTROL_OK; }
    protocol_probe& probe;
};
class composition_protocol final : public sx_app::uvc_protocol {
public:
    composition_protocol(sx_app::application_control& app, std::unique_ptr<hal::uvc_device> usb, protocol_probe& probe)
        : m_app(app), m_usb(std::move(usb)), m_probe(probe) { ++m_probe.creations; }
    ~composition_protocol() override {
        check(m_probe.callbacks_finished, "protocol callbacks joined before owner destruction");
        m_probe.destroyed_after_app = !m_probe.app_alive;
    }
    int prepareUvc(const std::string&) override {
        if (!m_probe.prepared) { ++m_probe.preparations; m_probe.prepared = true; m_probe.callbacks_finished = false; }
        return hal::CONTROL_OK;
    }
    int preparation_status() const override { return m_probe.prepared ? hal::CONTROL_OK : hal::CONTROL_INVALID_STATE; }
    void beginReleaseUvc() override { m_app.query_camera_status(); return; }
    int releaseUvc() override { ++m_probe.releases; m_probe.prepared = false; m_probe.callbacks_finished = true; return 0; }
    int abort() override { ++m_probe.aborts; m_probe.prepared = false; m_probe.callbacks_finished = true; return 0; }
    void tick() override { return; }
    void wait_for_work(std::chrono::milliseconds) override { return; }
    bool settled() const override { return true; }
    int cleanup_status() const override { return 0; }
private:
    sx_app::application_control& m_app;
    std::unique_ptr<hal::uvc_device> m_usb;
    protocol_probe& m_probe;
};
std::unique_ptr<sx_app::uvc_protocol> create_composition_protocol(sx_app::application_control& app,
    std::unique_ptr<hal::uvc_device> usb)
{
    auto* backend = dynamic_cast<composition_usb*>(usb.get());
    check(backend != nullptr, "composition protocol receives owned HAL device");
    auto& probe = backend->probe;
    return std::make_unique<composition_protocol>(app, std::move(usb), probe);
}
void test_explicit_service_composition()
{
    {
        camera_factory factory;
        factory.support_uvc = true;
        hal::pipeline graph;
        check(graph.init() == 0, "initialize independent service cleanup fixture");
        sx_app::uvc_service uvc(factory, graph);
        hal::uvc_stream_preparation context;
        const hal::uvc_stream_config config{hal::video_codec::H264, 1920, 1080, 30, 1};
        check(uvc.resolveStream(config, context) == 0 && uvc.prepareStream(std::move(context)) == 0 &&
              uvc.startStream() == 0, "App starts independent UVC service media");
        const auto source = graph.get_node(hal::HW_TYPE_SENSOR, 0);
        {
            sx_app::camera_service camera(factory, graph);
            check(camera.preparePreview(true) == 0 && camera.startPreview() == 0,
                  "camera service can share source under explicit preserve-source policy");
            factory.events.clear();
        }
        check(graph.get_feature_status("uvc").running && graph.get_node(hal::HW_TYPE_SENSOR, 0) == source &&
              !graph.get_feature_status("preview").exists &&
              std::find(factory.events.begin(), factory.events.end(), "stop sensor") == factory.events.end(),
              "destroying camera service releases only own preview and preserves UVC owner");
        check(uvc.releaseStreamResources() == 0, "App independently releases UVC media");
        uvc.completeStreamRelease();
        check(graph.deinit() == 0, "independent service cleanup fixture complete");
    }
    {
        camera_factory factory;
        hal::pipeline graph;
        check(graph.init() == 0, "initialize optional USB protocol fixture");
        sx_app::uvc_service uvc(factory, graph);
        protocol_probe probe;
        composition_app app(probe);
        check(uvc.prepareUvc(app) == hal::CONTROL_UNSUPPORTED && uvc.settled() && uvc.releaseUvc() == 0 &&
              !uvc.streamStatus().resources_present && factory.events.empty(),
              "Web-only composition has no protocol dependency or hidden media preparation");
    }
    {
        camera_factory factory;
        hal::pipeline graph;
        check(graph.init() == 0, "initialize App-before-protocol binding fixture");
        protocol_probe probe;
        {
            sx_app::uvc_service uvc(factory, graph, std::make_unique<composition_usb>(probe), create_composition_protocol);
            check(probe.creations == 0 && factory.events.empty(), "UVC service construction defers App-dependent protocol creation");
            {
                composition_app app(probe);
                sx_app::uvc_protocol_scope scope(uvc);
                check(uvc.prepareUvc(app) == 0 && uvc.prepareUvc(app) == 0 && probe.creations == 1 &&
                      probe.preparations == 1 && !uvc.streamStatus().resources_present && factory.events.empty(),
                      "late USB binding registers once and never chooses Sensor or media format");
                uvc.beginReleaseUvc();
                check(uvc.settled() && uvc.releaseUvc() == 0, "explicit framework shutdown while App alive");
                scope.dismiss();
            }
            check(!probe.app_alive && probe.callbacks_finished && probe.aborts == 0,
                  "normal release finishes callbacks before App destruction without emergency abort");
        }
        check(probe.destroyed_after_app && probe.app_queries == 1,
              "App-owned UVC service can be destroyed later without protocol accessing stale App");
    }
    {
        camera_factory factory;
        hal::pipeline graph;
        check(graph.init() == 0, "initialize exceptional USB scope fixture");
        protocol_probe probe;
        {
            sx_app::uvc_service uvc(factory, graph, std::make_unique<composition_usb>(probe), create_composition_protocol);
            try {
                composition_app app(probe);
                sx_app::uvc_protocol_scope scope(uvc);
                check(uvc.prepareUvc(app) == 0, "USB prepared before simulated App exception");
                throw std::runtime_error("injected App exception");
            } catch (const std::runtime_error&) {}
            check(!probe.app_alive && probe.callbacks_finished && probe.aborts == 1 && probe.app_queries == 1,
                  "exception scope returns business control and joins callbacks before App is destroyed");
        }
        check(probe.destroyed_after_app, "late service destruction after exceptional shutdown is independent from App lifetime");
    }
    return;
}
}

int main()
{
    test_app_owned_pipeline();
    test_pipeline_preview_preparation();
    test_pipeline_recording_preparation();
    test_pipeline_uvc_stream_preparation();
    test_pipeline_video_reconfiguration();
    test_uvc_stream_session_extraction();
    test_explicit_service_composition();
    const hal::uvc_stream_config h264{hal::video_codec::H264, 1920, 1080, 30, 1};
    {
        camera_factory factory;
        hal::pipeline camera_pipeline(factory.create_pipeline_backend());
        check(camera_pipeline.init() == 0, "initialize App-owned pipeline");
        sx_app::camera_service camera_service(factory, camera_pipeline);
        sx_app::uvc_service camera_uvc(factory, camera_pipeline);
        sx_app::video_coordinator camera(camera_service, camera_uvc, camera_pipeline);
        check(camera.prepareRecording(sx_app::recording_request{}) == 0, "prepare recording without UVC support");
        factory.events.clear();
        check(camera.startUvc(h264) == hal::CONTROL_UNSUPPORTED, "unsupported sink rejected before takeover");
        check(camera.getStatus().recording_prepared &&
            std::find(factory.events.begin(), factory.events.end(), "deinit file") == factory.events.end(),
            "unsupported UVC must not dispose recording");
    }
    for (const auto codec : {hal::video_codec::H264, hal::video_codec::MJPEG}) {
        camera_factory factory;
        factory.support_uvc = true;
        hal::pipeline camera_pipeline(factory.create_pipeline_backend());
        check(camera_pipeline.init() == 0, "initialize App-owned pipeline");
        sx_app::camera_service camera_service(factory, camera_pipeline);
        sx_app::uvc_service camera_uvc(factory, camera_pipeline);
        sx_app::video_coordinator camera(camera_service, camera_uvc, camera_pipeline);
        auto config = h264; config.codec = codec;
        check(camera.preparePreview() == 0 && camera.startPreview() == 0 &&
            camera.prepareRecording(sx_app::recording_request{}) == 0, "prepare preview and recording preheat");
        check(camera.startUvc(config) == 0, "take over recording preheat for both codecs");
        auto state = camera.getStatus();
        check(state.preview_running && state.uvc_stream_resources_ready && state.uvc_running && !state.recording_prepared &&
            !state.recording_resources_present, "UVC stream start keeps preview but disposes preheat");
        check(camera.startUvc(config) == 0, "same running UVC specification is idempotent");
        auto conflict = config; conflict.width = 1280;
        check(camera.startUvc(conflict) == hal::CONTROL_RESOURCE_BUSY, "running specification cannot change");
        check(camera.prepareRecording(sx_app::recording_request{}) == hal::CONTROL_RESOURCE_BUSY,
            "running UVC prevents recording");
        check(camera.stopUvc() == 0, "UVC stop releases stream but not platform service");
        check(!camera.getStatus().uvc_stream_resources_ready && !camera.getStatus().uvc_running &&
            !camera.getStatus().uvc_resources_present,
            "stop releases video configuration independently from platform preparation");
        check(camera.startUvc(config) == 0 && camera.stopUvc() == 0, "restart then release UVC");
        state = camera.getStatus();
        check(state.preview_running && !state.uvc_resources_present && !state.recording_prepared,
            "normal release keeps preview and does not restore old preheat");
        check(camera.prepareRecording(sx_app::recording_request{}) == 0, "explicitly prepare recording again");
    }
    {
        camera_factory factory;
        factory.support_uvc = true;
        hal::pipeline camera_pipeline(factory.create_pipeline_backend());
        check(camera_pipeline.init() == 0, "initialize App-owned pipeline");
        sx_app::camera_service camera_service(factory, camera_pipeline);
        sx_app::uvc_service camera_uvc(factory, camera_pipeline);
        sx_app::video_coordinator camera(camera_service, camera_uvc, camera_pipeline);
        check(camera.prepareRecording(sx_app::recording_request{}) == 0 && camera.startRecording() == 0,
            "prepare active recording");
        factory.events.clear();
        const auto path = camera.getStatus().recording_path;
        check(camera.startUvc(h264) == hal::CONTROL_RESOURCE_BUSY && factory.events.empty() &&
            camera.getStatus().recording_running && camera.getStatus().recording_path == path,
            "active recording rejected without hardware changes");
    }
    {
        camera_factory factory;
        factory.support_uvc = true; factory.support_display_size = true;
        hal::pipeline camera_pipeline(factory.create_pipeline_backend());
        check(camera_pipeline.init() == 0, "initialize App-owned pipeline");
        sx_app::camera_service camera_service(factory, camera_pipeline);
        sx_app::uvc_service camera_uvc(factory, camera_pipeline);
        sx_app::video_coordinator camera(camera_service, camera_uvc, camera_pipeline);
        check(camera.preparePreview() == 0 && camera.startPreview() == 0 &&
            camera.prepareRecording(sx_app::recording_request{}) == 0, "portrait preheat for takeover rollback");
        const auto before = camera.getStatus();
        factory.fail_uvc_init = 1;
        check(camera.startUvc(h264) == hal::CONTROL_IO_ERROR, "inject UVC init failure after source change");
        const auto after = camera.getStatus();
        check(after.preview_running && after.recording_prepared && !after.uvc_resources_present &&
            !after.uvc_restore_pending && before.sensor && after.sensor &&
            before.sensor->width == after.sensor->width && before.sensor->height == after.sensor->height &&
            before.recording && after.recording &&
            before.recording->encoder.width == after.recording->encoder.width &&
            before.recording->encoder.height == after.recording->encoder.height,
            "failed takeover restores exact old portrait source and preheat");
    }
    {
        camera_factory factory;
        factory.support_uvc = true;
        hal::pipeline camera_pipeline(factory.create_pipeline_backend());
        check(camera_pipeline.init() == 0, "initialize App-owned pipeline");
        sx_app::camera_service camera_service(factory, camera_pipeline);
        sx_app::uvc_service camera_uvc(factory, camera_pipeline);
        sx_app::video_coordinator camera(camera_service, camera_uvc, camera_pipeline);
        check(camera.prepareRecording(sx_app::recording_request{}) == 0,
            "recording preheat before UVC actual start failure");
        factory.fail_uvc_start = true;
        check(camera.startUvc(h264) == hal::CONTROL_IO_ERROR && camera.getStatus().recording_prepared &&
            !camera.getStatus().uvc_resources_present && !camera.getStatus().uvc_restore_pending,
            "actual stream start failure restores old recording preheat");
        factory.fail_uvc_start = false;
    }
    {
        camera_factory factory;
        factory.support_uvc = true;
        hal::pipeline camera_pipeline(factory.create_pipeline_backend());
        check(camera_pipeline.init() == 0, "initialize App-owned pipeline");
        sx_app::camera_service camera_service(factory, camera_pipeline);
        sx_app::uvc_service camera_uvc(factory, camera_pipeline);
        sx_app::video_coordinator camera(camera_service, camera_uvc, camera_pipeline);
        check(camera.startUvc(h264) == 0, "UVC works without preview preparation");
        factory.fail_uvc_stop = true;
        check(camera.stopUvc() != 0 && camera.getStatus().uvc_resources_present &&
            camera.prepareRecording(sx_app::recording_request{}) == hal::CONTROL_RESOURCE_BUSY,
            "failed stop retains UVC resource barrier");
        factory.fail_uvc_stop = false; factory.fail_uvc_release = true;
        check(camera.stopUvc() != 0 && camera.getStatus().uvc_resources_present,
            "failed deinit also retains barrier");
        factory.fail_uvc_release = false;
        check(camera.stopUvc() == 0 && !camera.getStatus().uvc_resources_present &&
            camera.prepareRecording(sx_app::recording_request{}) == 0, "retry UVC cleanup then prepare recording");
    }
    {
        camera_factory factory;
        factory.support_uvc = true;
        hal::pipeline camera_pipeline(factory.create_pipeline_backend());
        check(camera_pipeline.init() == 0, "initialize App-owned pipeline");
        sx_app::camera_service camera_service(factory, camera_pipeline);
        sx_app::uvc_service camera_uvc(factory, camera_pipeline);
        sx_app::video_coordinator camera(camera_service, camera_uvc, camera_pipeline);
        check(camera.prepareRecording(sx_app::recording_request{}) == 0, "preheat before rollback cleanup failure");
        factory.fail_uvc_init = 1; factory.fail_uvc_release = true;
        check(camera.startUvc(h264) != 0 && camera.getStatus().uvc_restore_pending &&
            camera.prepareRecording(sx_app::recording_request{}) == hal::CONTROL_RESOURCE_BUSY,
            "failed rollback exposes pending state and refuses new recording");
        factory.fail_uvc_release = false;
        check(camera.stopUvc() == 0 && camera.getStatus().recording_prepared &&
            !camera.getStatus().uvc_restore_pending, "release retries failed preparation rollback");
    }
    {
        camera_factory factory;
        factory.support_uvc = true;
        hal::pipeline camera_pipeline(factory.create_pipeline_backend());
        check(camera_pipeline.init() == 0, "initialize App-owned pipeline");
        sx_app::camera_service camera_service(factory, camera_pipeline);
        sx_app::uvc_service camera_uvc(factory, camera_pipeline);
        sx_app::video_coordinator camera(camera_service, camera_uvc, camera_pipeline);
        sx_app::camera_controller controller(camera);
        sx_app::camera_command command;
        command.operation = sx_app::camera_operation::start_uvc; command.uvc = h264;
        const auto accepted = controller.submit(command);
        check(accepted.status == sx_app::submission_status::accepted && controller.process_one(), "App UVC queued command");
        const auto result = controller.query(accepted.id);
        check(result && result->camera_status == 0 && controller.query_status().camera.uvc_stream_resources_ready,
            "UVC completion and state published through controller");
        check(!controller.acquire_session(), "monkey exclusive session cannot take UVC-owned camera");
    }

    {
        camera_factory factory;
        factory.support_uvc = true;
        hal::pipeline camera_pipeline(factory.create_pipeline_backend());
        check(camera_pipeline.init() == 0, "initialize App-owned pipeline");
        sx_app::camera_service camera_service(factory, camera_pipeline);
        sx_app::uvc_service camera_uvc(factory, camera_pipeline);
        sx_app::video_coordinator camera(camera_service, camera_uvc, camera_pipeline);
        check(camera.preparePreview() == 0 && camera.startPreview() == 0, "baseline without orientation capability");
        const auto baseline = camera.getStatus();
        const hal::uvc_stream_config portrait{hal::video_codec::H264, 1080, 1920, 30, 1};
        check(camera.startUvc(portrait) == 0 && camera.stopUvc() == 0,
            "release portrait UVC on a display without orientation queries");
        const auto restored = camera.getStatus();
        check(restored.sensor && baseline.sensor && restored.sensor->width == baseline.sensor->width &&
            restored.sensor->height == baseline.sensor->height && !restored.uvc_restore_pending,
            "missing orientation capability restores exact saved preview baseline");
    }
    {
        camera_factory factory;
        factory.support_uvc = true; factory.support_display_size = true;
        hal::pipeline camera_pipeline(factory.create_pipeline_backend());
        check(camera_pipeline.init() == 0, "initialize App-owned pipeline");
        sx_app::camera_service camera_service(factory, camera_pipeline);
        sx_app::uvc_service camera_uvc(factory, camera_pipeline);
        sx_app::video_coordinator camera(camera_service, camera_uvc, camera_pipeline);
        check(camera.preparePreview() == 0 && camera.startPreview() == 0 && camera.startUvc(h264) == 0,
            "landscape UVC over portrait preview");
        factory.last_scl->fail_next_config = true;
        check(camera.stopUvc() != 0 && camera.getStatus().uvc_restore_pending,
            "preview recovery failure remains visible after UVC release");
        check(camera.stopUvc() == 0 && !camera.getStatus().uvc_restore_pending,
            "explicit recovery clears stale automatic error and retries actual restoration");
        check(camera.prepareRecording(sx_app::recording_request{}) == 0,
            "recovery finally permits recording preparation");
    }
    // UVC/录像运行时只更新显示；相机/编码/SCL生命周期不受旋转影响。
    for (const bool uvc : {false, true}) {
        camera_factory factory;
        factory.support_uvc = true; factory.support_display_size = true;
        factory.initial_rotation = hal::display_rotation::ROTATION_90;
        hal::pipeline camera_pipeline(factory.create_pipeline_backend());
        check(camera_pipeline.init() == 0, "initialize App-owned pipeline");
        sx_app::camera_service camera_service(factory, camera_pipeline);
        sx_app::uvc_service camera_uvc(factory, camera_pipeline);
        sx_app::video_coordinator camera(camera_service, camera_uvc, camera_pipeline);
        check(camera.preparePreview() == 0 && camera.startPreview() == 0, "live presentation fixture");
        if (uvc) { check(camera.startUvc(h264) == 0, "start live UVC fixture"); }
        else { check(camera.prepareRecording(sx_app::recording_request{}) == 0 && camera.startRecording() == 0,
                     "start live recording fixture"); }
        const auto sensor = factory.last_sensor;
        const auto changes = sensor->mode_changes;
        const auto preview = factory.last_scl;
        const auto encoder = factory.last_encoder;
        for (const auto rotation : {hal::display_rotation::ROTATION_0, hal::display_rotation::ROTATION_90}) {
            factory.last_fb->rotation = rotation;
            factory.last_fb->recommended_size = rotation == hal::display_rotation::ROTATION_0
                ? hal::display_size{170,320} : hal::display_size{320,170};
            factory.events.clear();
            check(camera.pollDisplayRotation() == 0 && factory.last_fb->presentation == rotation,
                  "live encoding follows actual screen direction at display only");
            const auto state = camera.getStatus();
            check(factory.events.empty() && sensor->mode_changes == changes && factory.last_scl == preview &&
                  factory.last_encoder == encoder && state.sensor && state.sensor->width == 3840 &&
                  (uvc ? state.uvc_running : state.recording_running),
                  "presentation never changes or stops source, preview channel, or encoding resources");
        }
        factory.last_fb->presentation_status = hal::CONTROL_IO_ERROR;
        check(camera.pollDisplayRotation() == hal::CONTROL_IO_ERROR && factory.events.empty(),
              "presentation failure preserves running encoder");
        factory.last_fb->presentation_status = hal::CONTROL_OK;
        check(camera.pollDisplayRotation() == 0, "presentation retries after transient error");
        factory.last_fb->rotation = hal::display_rotation::ROTATION_0;
        factory.last_fb->recommended_size = {170,320};
        if (uvc) { check(camera.stopUvc() == 0, "stop UVC resumes adaptive sensor selection"); }
        else { check(camera.stopRecording() == 0 && camera.pollDisplayRotation() == 0,
                     "recording stop resumes adaptive sensor selection"); }
        check(camera.getStatus().sensor && camera.getStatus().sensor->width == 1728,
              "stopped encoding permits portrait sensor after display-only updates");
    }
    // 种子1/算法3的关键序列：录像停止后，预览启停及旋转只更新预热，随后可再次录像。
    {
        camera_factory factory;
        factory.support_display_size = true;
        hal::pipeline camera_pipeline(factory.create_pipeline_backend());
        check(camera_pipeline.init() == 0, "initialize App-owned pipeline");
        sx_app::camera_service camera_service(factory, camera_pipeline);
        sx_app::uvc_service camera_uvc(factory, camera_pipeline);
        sx_app::video_coordinator camera(camera_service, camera_uvc, camera_pipeline);
        check(camera.preparePreview() == 0 && camera.prepareRecording(sx_app::recording_request{}) == 0 &&
              camera.startRecording() == 0 && camera.stopRecording() == 0,
              "prepare stopped recording preheat for single-node regression");
        for (unsigned i = 0; i < 2; ++i) {
            factory.events.clear();
            check(camera.startPreview() == 0 && camera.stopPreview() == 0,
                  "preview restart alongside stopped recording preheat");
            factory.last_fb->rotation = i == 0 ? hal::display_rotation::ROTATION_90 : hal::display_rotation::ROTATION_0;
            factory.last_fb->recommended_size = i == 0 ? hal::display_size{320,170} : hal::display_size{170,320};
            check(camera.pollDisplayRotation() == 0, "rotate with stopped recording preheat");
            check(std::find(factory.events.begin(), factory.events.end(), "start file") == factory.events.end() &&
                  std::find(factory.events.begin(), factory.events.end(), "start venc") == factory.events.end(),
                  "preview and preheat rotation do not start recording consumers");
            const auto state = camera.getStatus();
            check(state.recording_prepared && !state.recording_running && !state.recording_runtime_active,
                  "recording retains only preparation after preview operations");
        }
        check(camera.releasePreview() == 0, "release preview before second recording");
        factory.events.clear();
        check(camera.startRecording() == 0 &&
              std::count(factory.events.begin(), factory.events.end(), "start file") == 1 &&
              std::count(factory.events.begin(), factory.events.end(), "start venc") == 1,
              "second recording explicitly starts its consumers once");
        check(camera.deinit() == 0, "cleanup single-node camera regression");
    }

    // 用可注入平台方向控制触发真实camera编排；不通过Web直接操作BSP。
    {
        camera_factory factory;
        factory.support_display_size = true;
        class orientation_control final : public hal::orientation_test_control {
        public:
            explicit orientation_control(camera_factory& factory) : factory(factory) {}
            camera_factory& factory;
            bool enabled = false;
            int set_test_enabled(bool value) override {
                enabled = value;
                if (!value) { return set_direction(hal::display_rotation::ROTATION_0); }
                return 0;
            }
            int set_direction(hal::display_rotation rotation) {
                factory.initial_rotation = rotation;
                if (factory.last_fb) {
                    factory.last_fb->rotation = rotation;
                    factory.last_fb->recommended_size = rotation == hal::display_rotation::ROTATION_90
                        ? hal::display_size{320,170} : hal::display_size{170,320};
                }
                return 0;
            }
            int set_test_rotation(hal::display_rotation rotation) override {
                return enabled ? set_direction(rotation) : hal::CONTROL_INVALID_STATE;
            }
        } orientation(factory);
        hal::pipeline camera_pipeline(factory.create_pipeline_backend());
        check(camera_pipeline.init() == 0, "initialize App-owned pipeline");
        sx_app::camera_service camera_service(factory, camera_pipeline);
        sx_app::uvc_service camera_uvc(factory, camera_pipeline);
        sx_app::video_coordinator camera(camera_service, camera_uvc, camera_pipeline);
        check(camera.preparePreview() == 0 && camera.startPreview() == 0 &&
              camera.prepareRecording(sx_app::recording_request{}) == 0, "prepare rotation session fixture");
        sx_app::camera_controller control(camera, &orientation);
        check(control.submit({sx_app::camera_operation::test_landscape, {}}).status == sx_app::submission_status::invalid_command,
              "ordinary client cannot enable simulation");
        const auto token = control.acquire_session();
        check(token.has_value(), "rotation session acquires idle recording preheat");
        auto run = [&](sx_app::camera_operation op) {
            const auto command = control.submit_session(*token, {op, {}});
            check(command.status == sx_app::submission_status::accepted && control.process_one(), "execute session rotation command");
            return *control.query(command.id)->camera_status;
        };
        check(run(sx_app::camera_operation::test_landscape) == 0, "landscape reuses normal rotation path");
        auto state = control.query_status();
        check(state.camera.sensor->width == 3840 && state.camera.preview_output->width == 302 &&
              state.camera.recording->encoder.width == 3840 && state.camera.preview_running && !state.camera.recording_running,
              "simulated rotation updates source preview and recording preheat");
        check(run(sx_app::camera_operation::start_recording) == 0, "start before protected rotation");
        check(run(sx_app::camera_operation::test_orientation_release) == hal::CONTROL_WOULD_BLOCK && orientation.enabled,
              "active recording cannot return physical orientation source");
        check(run(sx_app::camera_operation::test_portrait) == hal::CONTROL_WOULD_BLOCK &&
              control.query_status().camera.test_rotation == hal::display_rotation::ROTATION_90 &&
              control.query_status().camera.recording_running, "running recording rejects simulation before changing source");
        check(run(sx_app::camera_operation::stop_recording) == 0 && run(sx_app::camera_operation::test_portrait) == 0,
              "stop allows portrait preheat update");
        check(run(sx_app::camera_operation::stop_preview) == 0 && run(sx_app::camera_operation::release_recording) == 0 &&
              run(sx_app::camera_operation::release_preview) == 0 && run(sx_app::camera_operation::test_orientation_release) == 0,
              "cleanup returns physical direction source");
        check(!orientation.enabled && !control.query_status().camera.test_rotation && control.release_session(*token),
              "simulation disabled before session returns");
        check(camera.deinit() == 0, "cleanup rotation fixture");
    }
    // 独占控制会话不抢占实际录像；录像停止后的预热可以交给长任务。
    {
        camera_factory factory;
        hal::pipeline camera_pipeline(factory.create_pipeline_backend());
        check(camera_pipeline.init() == 0, "initialize App-owned pipeline");
        sx_app::camera_service camera_service(factory, camera_pipeline);
        sx_app::uvc_service camera_uvc(factory, camera_pipeline);
        sx_app::video_coordinator camera(camera_service, camera_uvc, camera_pipeline);
        check(camera.prepareRecording(sx_app::recording_request{}) == 0 && camera.startRecording() == 0,
              "record before exclusive session checks");
        sx_app::camera_controller control(camera);
        factory.events.clear();
        check(!control.acquire_session() && factory.events.empty(), "active recording rejects session without disruption");
        const auto stopped = control.submit({sx_app::camera_operation::stop_recording, {}});
        check(stopped.status == sx_app::submission_status::accepted && control.process_one(), "stop through controller");
        const auto token = control.acquire_session();
        check(token && control.release_session(*token), "stopped recording preheat permits exclusive session");
        check(camera.deinit() == 0, "cleanup exclusive session fixture");
    }
    // 独立竖向录像预热后新增预览，无需重新创建公共源。
    {
        camera_factory factory;
        factory.support_display_size = true;
        hal::pipeline camera_pipeline(factory.create_pipeline_backend());
        check(camera_pipeline.init() == 0, "initialize App-owned pipeline");
        sx_app::camera_service camera_service(factory, camera_pipeline);
        sx_app::uvc_service camera_uvc(factory, camera_pipeline);
        sx_app::video_coordinator camera(camera_service, camera_uvc, camera_pipeline);
        check(camera.prepareRecording(sx_app::recording_request{}) == 0, "portrait recording preheat alone");
        const auto source = factory.last_sensor;
        const auto encoder = factory.last_encoder;
        const auto mode_changes = source->mode_changes;
        factory.events.clear();
        check(camera.preparePreview() == 0, "prepare preview over existing portrait preheat");
        check(factory.last_sensor == source && factory.last_encoder == encoder &&
              camera.getStatus().preview_output->width == 170 && camera.getStatus().preview_output->height == 302,
              "same-mode preview preserves preheat objects and fits portrait ratio");
        check(source->mode_changes == mode_changes, "same-mode preview does not change source");
        check(camera.releasePreview() == 0 && camera.preparePreview() == 0,
              "repeated preview release/prepare alongside retained recording");
        check(camera.deinit() == 0, "cleanup portrait reprepare fixture");
    }
    // 预览优先覆盖冲突的显式尺寸，仍保留编码/显式码率策略。
    {
        camera_factory factory;
        factory.support_display_size = true;
        hal::pipeline camera_pipeline(factory.create_pipeline_backend());
        check(camera_pipeline.init() == 0, "initialize App-owned pipeline");
        sx_app::camera_service camera_service(factory, camera_pipeline);
        sx_app::uvc_service camera_uvc(factory, camera_pipeline);
        sx_app::video_coordinator camera(camera_service, camera_uvc, camera_pipeline);
        sx_app::recording_request request;
        request.size_selection = sx_app::recording_size_selection::explicit_size;
        request.encoder.width = 1080; request.encoder.height = 1920;
        request.bitrate_selection = sx_app::recording_bitrate_selection::explicit_bitrate;
        request.encoder.bitrate_bps = 20000000;
        check(camera.prepareRecording(request) == 0, "explicit portrait preheat before landscape preview");
        const auto source = factory.last_sensor;
        const auto encoder = factory.last_encoder;
        const auto recording_scl = factory.last_recording_scl;
        factory.initial_rotation = hal::display_rotation::ROTATION_90;
        factory.events.clear();
        check(camera.preparePreview() == 0, "preview priority reconfigures portrait preheat to landscape");
        sx_app::resolved_recording_config selected;
        check(camera.getRecordingSelection(selected) == 0 &&
              selected.request.size_selection == sx_app::recording_size_selection::automatic_maximum &&
              selected.config.encoder.width == 3840 && selected.config.encoder.height == 2160 &&
              selected.config.encoder.bitrate_bps == 20000000 &&
              selected.request.bitrate_selection == sx_app::recording_bitrate_selection::explicit_bitrate,
              "priority replaces old size intent and selects maximum while preserving bitrate policy");
        check(factory.last_sensor == source && factory.last_encoder == encoder && factory.last_recording_scl == recording_scl,
              "priority reconfigure retains logical preheat nodes");
        check(std::find(factory.events.begin(), factory.events.end(), "start venc") == factory.events.end(),
              "priority preparation never starts recording");
        check(camera.releasePreview() == 0, "release priority preview");
        check(camera.startRecording() == 0, "start recording to verify setting lock");
        factory.initial_rotation = hal::display_rotation::ROTATION_0;
        factory.events.clear();
        check(camera.preparePreview() == hal::CONTROL_WOULD_BLOCK,
              "running recording rejects preview-required source switch");
        check(factory.events.empty(), "running recording not stopped or rebound by rejected preview");
        check(camera.deinit() == 0, "cleanup priority fixture");
    }
    // 新预览节点失败时精确恢复旧源、显式录像请求及预热配置。
    {
        camera_factory factory;
        factory.support_display_size = true;
        hal::pipeline camera_pipeline(factory.create_pipeline_backend());
        check(camera_pipeline.init() == 0, "initialize App-owned pipeline");
        sx_app::camera_service camera_service(factory, camera_pipeline);
        sx_app::uvc_service camera_uvc(factory, camera_pipeline);
        sx_app::video_coordinator camera(camera_service, camera_uvc, camera_pipeline);
        sx_app::recording_request request;
        request.size_selection = sx_app::recording_size_selection::explicit_size;
        request.encoder.width = 1080; request.encoder.height = 1920;
        check(camera.prepareRecording(request) == 0, "preheat before failed preview");
        const auto source = factory.last_sensor;
        const auto encoder = factory.last_encoder;
        factory.initial_rotation = hal::display_rotation::ROTATION_90;
        encoder->fail_next_config = true;
        check(camera.preparePreview() != 0 && camera.getStatus().sensor->width == 1728 &&
              !camera.getStatus().preview_preparation_restore_pending,
              "failed preheat encoder reconfigure restores old source without pending preview");
        factory.change_rotation_on_confirmation = true;
        check(camera.preparePreview() == hal::CONTROL_WOULD_BLOCK &&
              camera.getStatus().sensor->width == 1728 && !camera.getStatus().preview_resources_present,
              "direction changed during preparation rolls back source and new preview resources");
        sx_app::resolved_recording_config unchanged;
        check(camera.getRecordingSelection(unchanged) == 0 &&
              unchanged.request.size_selection == sx_app::recording_size_selection::explicit_size &&
              unchanged.config.encoder.width == 1080,
              "direction confirmation failure preserves explicit recording intent");
        factory.change_rotation_on_confirmation = false;
        factory.fail_fb = true;
        check(camera.preparePreview() != 0, "preview fb init fails after priority source change");
        sx_app::resolved_recording_config selected;
        check(camera.getRecordingSelection(selected) == 0 &&
              selected.request.size_selection == sx_app::recording_size_selection::explicit_size &&
              selected.config.encoder.width == 1080 && camera.getStatus().sensor->width == 1728 &&
              !camera.getStatus().preview_resources_present,
              "failed preview restores old portrait source and explicit request");
        check(factory.last_sensor == source && factory.last_encoder == encoder, "rollback keeps preheat objects");
        factory.fail_deinit_fb = true;
        check(camera.preparePreview() != 0 && camera.getStatus().preview_preparation_restore_pending,
              "failed fb cleanup preserves source restore record");
        check(camera.startRecording() == hal::CONTROL_INVALID_STATE && camera.releaseRecording() != 0,
              "pending preview cleanup protects preheat recovery dependencies");
        factory.fail_fb = false;
        factory.fail_deinit_fb = false;
        check(camera.retryPreviewReconfiguration() == 0 && !camera.getStatus().preview_preparation_restore_pending,
              "explicit recovery works without prepared preview");
        check(camera.getRecordingSelection(selected) == 0 && selected.config.encoder.width == 1080 &&
              selected.request.size_selection == sx_app::recording_size_selection::explicit_size,
              "deferred recovery restores request as well as hardware parameters");
        check(camera.preparePreview() == 0 && camera.deinit() == 0, "retry preview after cleanup recovery");
    }
    {
        camera_factory factory;
        factory.support_display_size = true;
        hal::pipeline camera_pipeline(factory.create_pipeline_backend());
        check(camera_pipeline.init() == 0, "initialize App-owned pipeline");
        sx_app::camera_service camera_service(factory, camera_pipeline);
        sx_app::uvc_service camera_uvc(factory, camera_pipeline);
        sx_app::video_coordinator camera(camera_service, camera_uvc, camera_pipeline);
        check(camera.preparePreview() == 0 && camera.startPreview() == 0,
              "preview for failed preparation cleanup");
        factory.last_fb->rotation = hal::display_rotation::ROTATION_90;
        factory.last_fb->recommended_size = {320, 170};
        factory.fail_file = true;
        factory.fail_deinit_file = true;
        check(camera.prepareRecording(sx_app::recording_request{}) != 0,
              "recording rollback cannot yet clear failed file node");
        check(camera.releasePreview() == hal::CONTROL_INVALID_STATE,
              "pending source snapshot prevents premature preview release");
        check(camera.deinit() != 0, "failed deinit retains preview for later source recovery");
        factory.fail_deinit_file = false;
        factory.fail_file = false;
        check(camera.releaseRecording() == 0, "retry failed recording cleanup and restore source");
        hal::sensor_mode mode;
        check(factory.last_sensor->get_mode(mode) == 0 && mode.width == 1728 && mode.height == 3072,
              "source snapshot survives failed cleanup and deinit");
        check(camera.deinit() == 0, "deinit succeeds after deferred cleanup");
    }
    {
        camera_factory factory;
        factory.support_display_size = true;
        hal::pipeline camera_pipeline(factory.create_pipeline_backend());
        check(camera_pipeline.init() == 0, "initialize App-owned pipeline");
        sx_app::camera_service camera_service(factory, camera_pipeline);
        sx_app::uvc_service camera_uvc(factory, camera_pipeline);
        sx_app::video_coordinator camera(camera_service, camera_uvc, camera_pipeline);
        check(camera.preparePreview() == 0 && camera.startPreview() == 0,
              "initial portrait source follows screen before first start");
        factory.last_fb->rotation = hal::display_rotation::ROTATION_90;
        factory.last_fb->recommended_size = {320, 170};
        const auto source = factory.last_sensor;
        const auto scl = factory.last_scl;
        factory.events.clear();
        sx_app::recording_request request;
        request.size_selection = sx_app::recording_size_selection::explicit_size;
        request.encoder.width = 1080; request.encoder.height = 1920;
        check(camera.prepareRecording(request) == hal::CONTROL_INVALID_ARGUMENT && factory.events.empty(),
              "reject direction conflict before modifying preview");
        request.encoder.width = 1280; request.encoder.height = 720;
        check(camera.prepareRecording(request) == hal::CONTROL_UNSUPPORTED && factory.events.empty(),
              "reject unlisted size before modifying preview");
        request = sx_app::recording_request{};
        factory.fail_file = true;
        check(camera.prepareRecording(request) != 0, "file preparation fails after source coordination");
        hal::sensor_mode mode;
        hal::scl_output_config output;
        check(source->get_mode(mode) == 0 && mode.width == 1728 && mode.height == 3072,
              "late recording failure restores previous sensor mode");
        check(scl->get_output_config(kPreviewOutput, output) == 0 && output.width == 170 && output.height == 302,
              "late recording failure restores exact previous preview config");
        factory.fail_file = false;
        check(camera.prepareRecording(request) == 0, "initial portrait preparation succeeds after recovery");
        sx_app::resolved_recording_config selected;
        check(camera.getRecordingSelection(selected) == 0 && selected.config.encoder.width == 3840 &&
              selected.config.encoder.height == 2160, "first preparation selects landscape maximum");
        check(factory.last_sensor == source && factory.last_scl == scl,
              "initial coordination retains preview objects");
        check(camera.deinit() == 0, "cleanup initially coordinated recording");
    }
    {
        camera_factory factory;
        factory.support_display_size = true;
        hal::pipeline camera_pipeline(factory.create_pipeline_backend());
        check(camera_pipeline.init() == 0, "initialize App-owned pipeline");
        sx_app::camera_service camera_service(factory, camera_pipeline);
        sx_app::uvc_service camera_uvc(factory, camera_pipeline);
        sx_app::video_coordinator camera(camera_service, camera_uvc, camera_pipeline);
        check(camera.preparePreview() == 0, "prepare preview before automatic preheat");
        factory.last_fb->rotation = hal::display_rotation::ROTATION_90;
        factory.last_fb->recommended_size = {320, 170};
        check(camera.pollDisplayRotation() == 0 && camera.startPreview() == 0,
              "landscape source ready before preheat");
        check(camera.prepareRecording(sx_app::recording_request{}) == 0, "prepare automatic recording");
        const auto source = factory.last_sensor;
        const auto preview_scl = factory.last_scl;
        const auto recording_scl = factory.last_recording_scl;
        const auto encoder = factory.last_encoder;
        factory.last_fb->rotation = hal::display_rotation::ROTATION_0;
        factory.last_fb->recommended_size = {170, 320};
        factory.events.clear();
        check(camera.pollDisplayRotation() == 0, "reconfigure preheated recording with portrait source");
        sx_app::resolved_recording_config resolved;
        check(camera.getRecordingSelection(resolved) == 0 &&
              resolved.config.encoder.width == 1080 && resolved.config.encoder.height == 1920 &&
              resolved.config.encoder.bitrate_bps == 31457280,
              "portrait chooses supported maximum and recommended bitrate");
        check(factory.last_sensor == source && factory.last_scl == preview_scl &&
              factory.last_recording_scl == recording_scl && factory.last_encoder == encoder,
              "coordinated reconfiguration retains HAL objects");
        check(std::find(factory.events.begin(), factory.events.end(), "deinit venc") != factory.events.end() &&
              std::find(factory.events.begin(), factory.events.end(), "start venc") == factory.events.end() &&
              std::find(factory.events.begin(), factory.events.end(), "start file") == factory.events.end(),
              "refresh encoder resources without starting recording");
        factory.last_fb->rotation = hal::display_rotation::ROTATION_90;
        factory.last_fb->recommended_size = {320, 170};
        encoder->fail_next_config = true;
        check(camera.pollDisplayRotation() != 0, "encoder configuration failure restores old capture");
        hal::sensor_mode mode;
        check(source->get_mode(mode) == 0 && mode.width == 1728 && mode.height == 3072,
              "failed preheat restores source mode");
        check(camera.getRecordingSelection(resolved) == 0 && resolved.config.encoder.width == 1080,
              "failed preheat does not publish target config");
        hal::venc_config encoder_config;
        check(encoder->get_config(encoder_config) == 0 && encoder_config.width == 1080,
              "failed preheat restores encoder config");
        check(camera.retryPreviewReconfiguration() == 0 && camera.pollDisplayRotation() == 0,
              "retry landscape preheat after old configuration restored");
        sx_app::recording_capabilities running_capabilities;
        check(camera.startRecording() == 0, "start prepared landscape recording");
        factory.last_fb->rotation = hal::display_rotation::ROTATION_0;
        factory.last_fb->recommended_size = {170, 320};
        factory.events.clear();
        check(camera.queryRecordingCapabilities({}, running_capabilities) == 0 &&
              running_capabilities.sensor.width == 3840 && factory.events.empty(),
              "running capability query keeps locked landscape despite portrait screen");
        check(camera.pollDisplayRotation() == 0 && factory.events.empty() &&
              factory.last_fb->presentation == hal::display_rotation::ROTATION_0,
              "recording rotates display without source change");
        check(camera.stopRecording() == 0, "stop recording before direction coordination");
        factory.events.clear();
        check(camera.queryRecordingCapabilities({}, running_capabilities) == hal::CONTROL_WOULD_BLOCK &&
              running_capabilities.sensor.width == 3840 && factory.events.empty(),
              "stopped direction conflict returns busy without switching sensor or changing output");
        check(camera.pollDisplayRotation() == 0,
              "after stop next control poll updates preheat without release");
        factory.events.clear();
        check(camera.queryRecordingCapabilities({}, running_capabilities) == 0 &&
              running_capabilities.sensor.width == 1728 && running_capabilities.profiles.size() == 1 &&
              running_capabilities.profiles[0].width == 1080 && running_capabilities.profiles[0].height == 1920 &&
              factory.events.empty(), "portrait capability query excludes landscape sizes after coordination");
        check(camera.getRecordingSelection(resolved) == 0 && resolved.config.encoder.width == 1080,
              "stopped recording is preheated for latest direction");
        check(camera.deinit() == 0, "cleanup coordinated preheat");
    }
    {
        camera_factory factory;
        hal::pipeline camera_pipeline(factory.create_pipeline_backend());
        check(camera_pipeline.init() == 0, "initialize App-owned pipeline");
        sx_app::camera_service camera_service(factory, camera_pipeline);
        sx_app::uvc_service camera_uvc(factory, camera_pipeline);
        sx_app::video_coordinator camera(camera_service, camera_uvc, camera_pipeline);
        sx_app::recording_request request;
        sx_app::recording_capabilities capabilities;
        capabilities.sensor = {123, 456, 1, 1};
        factory.events.clear();
        check(camera.queryRecordingCapabilities({}, capabilities) == hal::CONTROL_INVALID_STATE &&
              capabilities.sensor.width == 123 && factory.events.empty(),
              "capability query before preparation does not allocate or overwrite output");
        check(camera.prepareRecording(request) == 0, "resolve automatic recording without preview");
        factory.events.clear();
        check(camera.queryRecordingCapabilities({}, capabilities) == 0 && capabilities.profiles.size() == 2 &&
              capabilities.sensor.width == 3840 && capabilities.profiles[0].width == 3840 &&
              capabilities.profiles[1].width == 1920 &&
              capabilities.profiles[0].recommended_bitrate_bps == 83886080 && factory.events.empty(),
              "prepared capability query filters aspect and returns recommendations without resource changes");
        {
            sx_app::camera_controller control(camera);
            sx_app::camera_command command;
            command.operation = sx_app::camera_operation::query_recording_capabilities;
            const auto queued = control.submit(command);
            check(queued.status == sx_app::submission_status::accepted && control.process_one(),
                  "capability command executes through control queue");
            const auto result = control.query(queued.id);
            check(result && result->camera_status == 0 && result->capabilities &&
                  result->capabilities->profiles.size() == 2 && result->capabilities->sensor.width == 3840 &&
                  factory.events.empty(), "query result carries capabilities without touching resources");
            command.capability_query.codec = hal::video_codec::MJPEG;
            const auto failed = control.submit(command);
            check(failed.status == sx_app::submission_status::accepted && control.process_one(),
                  "unsupported capability query also completes");
            check(control.query(failed.id)->camera_status == hal::CONTROL_UNSUPPORTED &&
                  !control.query(failed.id)->capabilities,
                  "failed query publishes no stale capability payload");
        }
        auto invalid_query = sx_app::recording_capability_query{};
        invalid_query.fps_den = 0;
        check(camera.queryRecordingCapabilities(invalid_query, capabilities) == hal::CONTROL_INVALID_ARGUMENT &&
              capabilities.profiles.size() == 2, "invalid query preserves last successful output");
        auto unsupported_query = sx_app::recording_capability_query{};
        unsupported_query.codec = hal::video_codec::MJPEG;
        check(camera.queryRecordingCapabilities(unsupported_query, capabilities) == hal::CONTROL_UNSUPPORTED &&
              capabilities.profiles.size() == 2 && factory.events.empty(),
              "unsupported codec does not change prepared encoder or old query output");
        sx_app::resolved_recording_config resolved;
        check(camera.getRecordingSelection(resolved) == 0 &&
              resolved.config.encoder.width == 3840 && resolved.config.encoder.bitrate_bps == 83886080,
              "camera saves automatic request and selected recommendation");
        check(camera.prepareRecording(request) == 0, "same request is idempotent");
        request.size_selection = sx_app::recording_size_selection::explicit_size;
        request.encoder.width = 1920; request.encoder.height = 1080;
        check(camera.prepareRecording(request) == hal::CONTROL_INVALID_STATE,
              "different request cannot overwrite prepared recording");
        check(camera.getRecordingSelection(resolved) == 0 && resolved.config.encoder.width == 3840,
              "rejected request preserves active selection");
        check(camera.releaseRecording() == 0, "release selected recording");
        check(camera.getRecordingSelection(resolved) == hal::CONTROL_INVALID_STATE,
              "released recording has no prepared selection");
        check(camera.prepareRecording(request) == 0, "prepare explicit size after release");
        check(camera.getRecordingSelection(resolved) == 0 && resolved.config.encoder.width == 1920,
              "explicit size uses listed bitrate");
        check(camera.releaseRecording() == 0, "release explicit size");
        request.encoder.width = 1080; request.encoder.height = 1920;
        check(camera.prepareRecording(request) == hal::CONTROL_INVALID_ARGUMENT,
              "reject explicit size conflicting with source direction");
        check(camera.getRecordingSelection(resolved) == hal::CONTROL_INVALID_STATE,
              "failed selection is not published");
        request = sx_app::recording_request{};
        factory.fail_file = true;
        check(camera.prepareRecording(request) != 0 &&
              camera.getRecordingSelection(resolved) == hal::CONTROL_INVALID_STATE,
              "late resource failure does not publish resolved request");
        factory.fail_file = false;
        check(camera.prepareRecording(request) == 0 && camera.releaseRecording() == 0,
              "retry automatic request after clean resource rollback");
        factory.support_display_size = true;
        check(camera.prepareRecording(request) == 0, "standalone portrait selects source before init");
        check(camera.getRecordingSelection(resolved) == 0 && resolved.config.encoder.width == 1080 &&
              resolved.config.encoder.height == 1920, "standalone portrait chooses maximum listed size");
        check(camera.releaseRecording() == 0, "release standalone portrait");
        factory.support_display_size = false;
        check(camera.deinit() == 0, "selection failure cleanup");
    }
    {
        camera_factory factory;
        factory.support_display_size = true;
        hal::pipeline camera_pipeline(factory.create_pipeline_backend());
        check(camera_pipeline.init() == 0, "initialize App-owned pipeline");
        sx_app::camera_service camera_service(factory, camera_pipeline);
        sx_app::uvc_service camera_uvc(factory, camera_pipeline);
        sx_app::video_coordinator camera(camera_service, camera_uvc, camera_pipeline);
        check(camera.preparePreview() == 0, "prepare stopped preview for retained-node resize");
        const auto original_scl = factory.last_scl;
        const auto original_fb = factory.last_fb;
        factory.last_fb->rotation = hal::display_rotation::ROTATION_90;
        factory.last_fb->recommended_size = {320, 170};
        factory.events.clear();
        check(camera.pollDisplayRotation() == 0, "resize prepared preview without release");
        check(factory.last_scl == original_scl && factory.last_fb == original_fb,
              "reconfiguration retains HAL nodes");
        for (const auto& event : factory.events) {
            check(event.find("init ") == std::string::npos && event.find("start ") != 0,
                  "prepared preview resize neither reinitializes nor starts nodes");
        }
        hal::scl_output_config output;
        check(original_scl->get_output_config(kPreviewOutput, output) == 0 &&
              output.width == 302 && output.height == 170, "apply landscape size on retained SCL");
        factory.last_fb->rotation = hal::display_rotation::ROTATION_0;
        factory.last_fb->recommended_size = {170, 320};
        original_scl->fail_next_config = true;
        check(camera.pollDisplayRotation() != 0, "partial SCL configuration failure triggers restore");
        check(original_scl->get_output_config(kPreviewOutput, output) == 0 && output.width == 302,
              "restore old dimensions on the same SCL");
        hal::sensor_mode restored_mode;
        check(factory.last_sensor->get_mode(restored_mode) == 0 && restored_mode.width == 3840 &&
              restored_mode.height == 2160, "downstream failure restores old source mode");
        check(camera.retryPreviewReconfiguration() == 0, "acknowledge restored configuration failure");
        factory.last_fb->rotation = hal::display_rotation::ROTATION_90;
        factory.last_fb->recommended_size = {1, 1};
        const auto before_invalid = factory.events;
        check(camera.pollDisplayRotation() != 0 && factory.events == before_invalid,
              "reject invalid display suggestion before stopping");
        factory.last_fb->recommended_size = {170, 320};
        factory.last_fb->rotation = hal::display_rotation::ROTATION_0;
        check(camera.startPreview() == 0, "start before stop failure");
        factory.fail_stop_fb = true;
        check(camera.pollDisplayRotation() != 0, "stop failure retains pending recovery");
        const auto before_retry = factory.events;
        check(camera.pollDisplayRotation() != 0 && factory.events == before_retry,
              "stop failure suspends automatic retries");
        factory.fail_stop_fb = false;
        check(camera.retryPreviewReconfiguration() == 0, "explicitly recover old running preview");
        check(original_scl->get_output_config(kPreviewOutput, output) == 0 && output.width == 302,
              "retry restores old size instead of applying new request");
        check(camera.pollDisplayRotation() == 0, "resize after explicit recovery");
        hal::sensor_mode adapted_mode;
        check(factory.last_sensor->get_mode(adapted_mode) == 0 &&
              adapted_mode.width == 1728 && adapted_mode.height == 3072,
              "portrait uses highest supported 9:16 mode");
        check(original_scl->get_output_config(kPreviewOutput, output) == 0 &&
              output.width == 170 && output.height == 302, "portrait fits source ratio without stretching");
        check(std::find(factory.events.begin(), factory.events.end(), "deinit isp") == factory.events.end() &&
              std::find(factory.events.begin(), factory.events.end(), "init isp") == factory.events.end(),
              "sensor mode changes preserve ISP channel and IQ state");
        const auto after_portrait = factory.events;
        check(camera.pollDisplayRotation() == 0 && factory.events == after_portrait,
              "stable direction and mode do not repeat ISP initialization");
        factory.last_fb->rotation = hal::display_rotation::ROTATION_90;
        factory.last_fb->recommended_size = {320, 170};
        factory.fail_start_fb = true;
        check(camera.pollDisplayRotation() != 0, "new and old start both fail");
        const auto after_failed_restore = factory.events;
        check(camera.pollDisplayRotation() != 0 && factory.events == after_failed_restore,
              "failed recovery waits for explicit action");
        factory.fail_start_fb = false;
        check(camera.deinit() == 0, "camera cleanup retries pending recovery before stopping");
    }
    {
        camera_factory factory;
        factory.support_display_size = true;
        hal::pipeline camera_pipeline(factory.create_pipeline_backend());
        check(camera_pipeline.init() == 0, "initialize App-owned pipeline");
        sx_app::camera_service camera_service(factory, camera_pipeline);
        sx_app::uvc_service camera_uvc(factory, camera_pipeline);
        sx_app::video_coordinator camera(camera_service, camera_uvc, camera_pipeline);
        check(camera.preparePreview() == 0 && camera.startPreview() == 0,
              "running preview for retained reconfiguration");
        const auto original_scl = factory.last_scl;
        factory.last_fb->rotation = hal::display_rotation::ROTATION_90;
        factory.last_fb->recommended_size = {320, 170};
        factory.events.clear();
        check(camera.pollDisplayRotation() == 0 && factory.last_scl == original_scl,
              "running resize retains original SCL");
        check(std::find(factory.events.begin(), factory.events.end(), "stop sensor") != factory.events.end() &&
              std::find(factory.events.begin(), factory.events.end(), "start sensor") != factory.events.end(),
              "restore original running state");
        check(camera.prepareRecording(sx_app::recording_config{}) == 0 && camera.startRecording() == 0,
              "recording protects shared source");
        factory.last_fb->rotation = hal::display_rotation::ROTATION_0;
        factory.last_fb->recommended_size = {170, 320};
        factory.events.clear();
        check(camera.pollDisplayRotation() == 0 && factory.events.empty() &&
              factory.last_fb->presentation == hal::display_rotation::ROTATION_0,
              "recording permits display-only rotation without pipeline changes");
        check(camera.stopRecording() == 0, "stop recording still retains prepared resources");
        factory.events.clear();
        check(camera.pollDisplayRotation() == hal::CONTROL_INVALID_ARGUMENT && factory.events.empty(),
              "legacy explicit landscape request rejects portrait preheat before changing source");
        check(camera.releaseRecording() == 0 && camera.pollDisplayRotation() == 0,
              "resume resize after recording resources are released");
        check(camera.deinit() == 0, "cleanup retained rotation fixture");
    }
    {
        camera_factory rotation_factory;
        hal::pipeline rotation_camera_pipeline(rotation_factory.create_pipeline_backend());
        check(rotation_camera_pipeline.init() == 0, "initialize App-owned pipeline");
        sx_app::camera_service rotation_camera_service(rotation_factory, rotation_camera_pipeline);
        sx_app::uvc_service rotation_camera_uvc(rotation_factory, rotation_camera_pipeline);
        sx_app::video_coordinator rotation_camera(rotation_camera_service, rotation_camera_uvc, rotation_camera_pipeline);
        check(rotation_camera.pollDisplayRotation() == hal::CONTROL_INVALID_STATE,
              "rotation polling requires prepared preview");
        check(rotation_camera.preparePreview() == 0, "prepare rotation polling fixture");
        auto display = rotation_factory.last_fb;
        check(rotation_camera.pollDisplayRotation() == hal::CONTROL_UNSUPPORTED &&
              rotation_camera.pollDisplayRotation() == hal::CONTROL_UNSUPPORTED &&
              display->rotation_queries == 2, "prepare queries direction once; unsupported polling is cached");
        check(rotation_camera.releasePreview() == 0 && rotation_camera.preparePreview() == 0,
              "reprepare resets rotation support detection");
        display = rotation_factory.last_fb;
        display->rotation_status = hal::CONTROL_OK;
        const auto events_before_polling = rotation_factory.events;
        check(rotation_camera.pollDisplayRotation() == 0, "record initial rotation");
        display->rotation_status = hal::CONTROL_INVALID_STATE;
        check(rotation_camera.pollDisplayRotation() == hal::CONTROL_INVALID_STATE,
              "report temporary direction read failure");
        display->rotation_status = hal::CONTROL_OK;
        display->rotation = hal::display_rotation::ROTATION_90;
        check(rotation_camera.pollDisplayRotation() == 0 &&
              rotation_camera.pollDisplayRotation() == 0 && display->rotation_queries == 5,
              "retry after failure and continue polling after direction changes");
        check(rotation_factory.events == events_before_polling,
              "rotation polling never reconfigures or starts or stops nodes");
        check(rotation_camera.releasePreview() == 0, "release rotation polling fixture");
        check(rotation_camera.pollDisplayRotation() == hal::CONTROL_INVALID_STATE,
              "released display is no longer queried");
    }
    {
        camera_factory failed_factory;
        hal::pipeline failed_camera_pipeline(failed_factory.create_pipeline_backend());
        check(failed_camera_pipeline.init() == 0, "initialize App-owned pipeline");
        sx_app::camera_service failed_camera_service(failed_factory, failed_camera_pipeline);
        sx_app::uvc_service failed_camera_uvc(failed_factory, failed_camera_pipeline);
        sx_app::video_coordinator failed_camera(failed_camera_service, failed_camera_uvc, failed_camera_pipeline);
        failed_factory.creation_status = hal::CONTROL_RESOURCE_BUSY;
        check(failed_camera.preparePreview() == hal::CONTROL_RESOURCE_BUSY,
              "camera preserves factory resource conflict");
        failed_factory.creation_status = hal::CONTROL_OK;
        check(failed_camera.preparePreview() == 0 && failed_camera.releasePreview() == 0,
              "camera retries after clean factory failure");
    }
    const hal::sensor_mode target{3840, 2160, 30, 1};
    hal::sensor_mode selected;
    check(sx_app::select_adaptive_sensor_mode({{4096, 3072, 30, 1}, {3840, 2160, 60, 1},
          {3840, 2160, 30, 1}, {1728, 3072, 30, 1}}, true, 30, 1, selected) == 0 &&
          selected.width == 3840 && selected.height == 2160 && selected.fps_num == 30,
          "adaptive selection rejects ROI-like ratio and avoids unnecessary high fps");
    check(sx_app::select_adaptive_sensor_mode({{3840, 2160, 30, 1}, {1728, 3072, 30, 1}},
          false, 60, 2, selected) == 0 && selected.width == 1728 && selected.height == 3072,
          "adaptive portrait uses actual output and rational fps");
    check(sx_app::select_sensor_mode({{1920, 1080, 30, 1}, {3840, 2160, 30000, 1001}},
          target, selected) == hal::CONTROL_UNSUPPORTED, "do not downgrade size or fps");
    check(sx_app::select_sensor_mode({{4096, 2160, 30, 1}, {7680, 4320, 30, 1},
          {3840, 2160, 60, 1}, {3840, 2160, 30000, 1000}}, target, selected) == 0 &&
          selected.width == 3840 && selected.fps_num == 30000,
          "rank aspect ratio then resolution then rational fps");
    // 直接使用功能接口：准备不启动，停止后可重启，释放后可重新准备。
    {
        camera_factory preview_factory;
        hal::pipeline preview_pipeline(preview_factory.create_pipeline_backend());
        check(preview_pipeline.init() == 0, "initialize App-owned pipeline");
        sx_app::camera_service preview_service(preview_factory, preview_pipeline);
        sx_app::uvc_service preview_uvc(preview_factory, preview_pipeline);
        sx_app::video_coordinator preview(preview_service, preview_uvc, preview_pipeline);
        check(preview.startPreview() == hal::CONTROL_INVALID_STATE,
              "startPreview before preparation must fail");
        check(preview.preparePreview() == 0, "preparePreview");
        hal::scl_output_config preview_output, unused_output;
        check(preview_factory.last_scl->get_output_config(kPreviewOutput, preview_output) == 0 &&
              preview_output.width == 170 && preview_output.height == 304 &&
              preview_output.use_full_input,
              "preview explicitly configures output 1 independently of platform defaults");
        check(preview_factory.last_scl->get_output_config(0, unused_output) == 0 &&
              unused_output.width == 3840 && unused_output.height == 2160,
              "preview leaves unused output 0 unchanged");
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
        const auto failed_start = preview.getStatus();
        check(!failed_start.preview_prepared && failed_start.preview_resources_present &&
              failed_start.preview_cleanup_required,
              "failed start keeps cleanup resources visible despite prepared=false");
        preview_factory.fail_start_fb = false;
        check(preview.startPreview() == hal::CONTROL_INVALID_STATE,
              "start failure must require release before retry");
        check(preview.releasePreview() == 0, "release after start failure");
        check(preview.preparePreview() == 0 && preview.startPreview() == 0,
              "start before stop failure");
        preview_factory.fail_stop_fb = true;
        check(preview.stopPreview() != 0, "propagate stop failure");
        const auto failed_stop = preview.getStatus();
        check(failed_stop.preview_resources_present && failed_stop.preview_runtime_active &&
              failed_stop.preview_cleanup_required,
              "partial stop exposes runtime refs and cleanup need");
        preview_factory.events.clear();
        check(preview.startPreview() == hal::CONTROL_INVALID_STATE &&
                  preview_factory.events.empty(), "partial stop must not falsely report restart success");
        check(preview.releasePreview() != 0, "retain state while stop keeps failing");
        preview_factory.fail_stop_fb = false;
        check(preview.releasePreview() == 0, "retry release after stop failure");
        const auto released = preview.getStatus();
        check(!released.preview_resources_present && !released.preview_cleanup_required &&
              !released.preview_runtime_active, "successful release clears cleanup state");
    }

    camera_factory factory;
    hal::pipeline camera_pipeline(factory.create_pipeline_backend());
    check(camera_pipeline.init() == 0, "initialize App-owned pipeline");
    sx_app::camera_service camera_service(factory, camera_pipeline);
    sx_app::uvc_service camera_uvc(factory, camera_pipeline);
    sx_app::video_coordinator camera(camera_service, camera_uvc, camera_pipeline);
    check(camera.start() == hal::CONTROL_INVALID_STATE, "start before init must fail");
    check(camera.init() == 0, "initialize preview");
    check(factory.events == std::vector<std::string>{"init sensor", "init isp", "connect sensor",
              "init scl", "connect isp", "configure preview scl", "init fb", "connect scl"},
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
    hal::scl_output_config restored_preview;
    check(factory.last_scl->get_output_config(kPreviewOutput, restored_preview) == 0 &&
          restored_preview.width == 170 && restored_preview.height == 304 &&
          restored_preview.use_full_input,
          "failed preview prepare does not restore an out-of-range default before deinit");
    check(factory.events == std::vector<std::string>{"init sensor", "init isp", "connect sensor",
              "init scl", "connect isp", "configure preview scl", "init fb", "deinit fb",
              "disconnect isp", "deinit scl",
              "disconnect sensor", "deinit isp",
              "deinit sensor"}, "release complete upstream chain after fb init failure");
    factory.fail_fb = false;
    check(camera.init() == 0 && camera.start() == 0 && camera.deinit() == 0,
          "camera must be reusable after cleanup");
    {
        camera_factory recording_factory;
        hal::pipeline recording_pipeline(recording_factory.create_pipeline_backend());
        check(recording_pipeline.init() == 0, "initialize App-owned pipeline");
        sx_app::camera_service recording_service(recording_factory, recording_pipeline);
        sx_app::uvc_service recording_uvc(recording_factory, recording_pipeline);
        sx_app::video_coordinator recording(recording_service, recording_uvc, recording_pipeline);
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
            "start file", "start venc", "start recording scl", "start isp", "start sensor"},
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
        check(recording_factory.last_scl != recording_factory.last_recording_scl,
              "preview and recording use different SCL objects");
        bool recording_isp_port_connected = false;
        for (const auto& event : recording_factory.events) {
            if (event == "connect isp output1") { recording_isp_port_connected = true; }
        }
        check(recording_isp_port_connected, "recording branches from ISP output 1");
        hal::scl_output_config preview_output, recording_output;
        check(recording_factory.last_scl->get_output_config(kPreviewOutput, preview_output) == 0 &&
              preview_output.width == 170 && preview_output.height == 304 &&
              recording_factory.last_recording_scl->get_output_config(kRecordingOutput, recording_output) == 0 &&
              recording_output.width == 3840 && recording_output.height == 2160,
              "preview and recording configure separate SCL instances");
        for (const auto& event : recording_factory.events) {
            check(event.find("start ") != 0 && event.find("stop ") != 0,
                  "recording prepare does not start nodes or interrupt preview");
        }
        recording_factory.events.clear();
        check(recording.startRecording() == 0 && recording_factory.events ==
              std::vector<std::string>{"start file", "start venc", "start recording scl"},
              "dynamic recording starts only its new branch");
        recording_factory.events.clear();
        check(recording.stopRecording() == 0 && recording_factory.events ==
              std::vector<std::string>{"stop recording scl", "stop venc", "stop file"},
              "record stop keeps shared upstream and preview running");
        recording_factory.events.clear();
        check(recording.releaseRecording() == 0, "release recording during preview");
        bool recording_scl_released = false;
        for (const auto& event : recording_factory.events) {
            if (event == "deinit recording scl") { recording_scl_released = true; }
        }
        check(recording_scl_released, "recording release deinitializes its own SCL");
        for (const auto& event : recording_factory.events) {
            check(event != "stop sensor" && event != "stop isp" && event != "stop scl" &&
                  event != "stop fb" && event != "deinit scl",
                  "dynamic release preserves preview resources");
        }
        check(recording.deinit() == 0, "whole camera cleanup stops both before release");

        check(recording.prepareRecording(config) == 0 && recording.startRecording() == 0 &&
              recording.preparePreview() == 0 && recording.startPreview() == 0,
              "prepare preview while recording is active in software fixture");
        recording_factory.events.clear();
        check(recording.releasePreview() == 0, "release preview while recording is active");
        for (const auto& event : recording_factory.events) {
            check(event != "stop sensor" && event != "stop isp" &&
                  event != "stop recording scl" && event != "stop venc" &&
                  event != "stop file" && event != "deinit recording scl",
                  "preview release preserves recording resources");
        }
        check(recording.deinit() == 0, "cleanup after inverse release order");

        recording_factory.fail_venc = true;
        check(recording.preparePreview() == 0 && recording.startPreview() == 0,
              "preview running before recording failure");
        hal::scl_output_config original_recording_output{false, {2, 4, 1920, 1080}, 1280, 720};
        recording_factory.initial_recording_output = original_recording_output;
        recording_factory.events.clear();
        check(recording.prepareRecording(config) != 0,
              "encoder init failure rolls back recording during preview");
        for (const auto& event : recording_factory.events) {
            check(event.find("stop ") != 0 && event != "deinit scl" && event != "deinit isp" &&
                  event != "deinit sensor", "failed recording prepare preserves active preview");
        }
        hal::scl_output_config restored;
        check(recording_factory.last_recording_scl->get_output_config(kRecordingOutput, restored) == 0 &&
              restored.width == 1280 && restored.height == 720 && !restored.use_full_input &&
              restored.crop.x == 2 && restored.crop.y == 4 &&
              restored.crop.width == 1920 && restored.crop.height == 1080,
              "encoder init failure restores recording SCL configuration before release");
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

#include "app/camera/camera.h"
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
    std::int32_t set_mode(const hal::sensor_mode& mode) override
    { ++mode_changes; m_mode = mode; return 0; }
    std::int32_t get_mode(hal::sensor_mode& mode) const override { mode = m_mode; return 0; }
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
                    bool& release_failure, std::vector<std::string>& events)
        : m_failures(failures), m_start_failure(start_failure), m_stop_failure(stop_failure),
          m_release_failure(release_failure), m_events(events) {}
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
};

class camera_factory final : public hal::node_factory {
public:
    bool support_uvc = false;
    unsigned fail_uvc_init = 0;
    bool fail_uvc_start = false, fail_uvc_stop = false, fail_uvc_release = false;
    std::shared_ptr<camera_encoder> last_encoder;
    std::shared_ptr<camera_sensor> last_sensor;
    std::shared_ptr<camera_fb> last_fb;
    bool fail_next_fb = false;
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
            last_encoder = std::make_shared<camera_encoder>(fail_venc, events);
            last_encoder->support_mjpeg = support_uvc;
            return {hal::CONTROL_OK, last_encoder};
        }
        if (type == hal::HW_TYPE_UVC_SINK) {
            return {hal::CONTROL_OK, std::make_shared<camera_uvc_sink>(fail_uvc_init,
                fail_uvc_start, fail_uvc_stop, fail_uvc_release, events)};
        }
        if (type == hal::HW_TYPE_BITSTREAM_SINK) {
            return {hal::CONTROL_OK, std::make_shared<camera_file>(fail_file, fail_start_file, fail_stop_file,
                                                  recording_path, events, fail_deinit_file)};
        }
        if (type == hal::HW_TYPE_LINUX_FB) {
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

int main()
{
    const hal::uvc_stream_config h264{hal::video_codec::H264, 1920, 1080, 30, 1};
    {
        camera_factory factory;
        sx_app::camera camera(factory);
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
        sx_app::camera camera(factory);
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
        sx_app::camera camera(factory);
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
        sx_app::camera camera(factory);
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
        sx_app::camera camera(factory);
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
        sx_app::camera camera(factory);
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
        sx_app::camera camera(factory);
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
        sx_app::camera camera(factory);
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
        sx_app::camera camera(factory);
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
        sx_app::camera camera(factory);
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
        sx_app::camera camera(factory);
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
        sx_app::camera camera(factory);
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
        sx_app::camera camera(factory);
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
        sx_app::camera camera(factory);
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
        sx_app::camera camera(factory);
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
        sx_app::camera camera(factory);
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
        sx_app::camera camera(factory);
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
        sx_app::camera camera(factory);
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
        sx_app::camera camera(factory);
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
        sx_app::camera camera(factory);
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
        sx_app::camera camera(factory);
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
        sx_app::camera camera(factory);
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
        sx_app::camera camera(factory);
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
        sx_app::camera rotation_camera(rotation_factory);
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
        sx_app::camera failed_camera(failed_factory);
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
        sx_app::camera preview(preview_factory);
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
    sx_app::camera camera(factory);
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

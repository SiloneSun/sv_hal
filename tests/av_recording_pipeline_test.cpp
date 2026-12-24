#include "hal/hal_pipeline.h"
#include "hal/hal_node_factory.h"
#include "hal/hal_av_recorder.h"
#include <cstdlib>
namespace {
void check(bool value) { if (!value) { std::abort(); } return; }
class plain : public hal::node {
public:
    plain(unsigned in, unsigned out) : node(in, out) {}
    unsigned starts = 0, stops = 0;
    std::int8_t init() override { return 0; }
    std::int8_t deinit() override { return 0; }
    std::int8_t start() override { ++starts; return 0; }
    std::int8_t stop() override { ++stops; return 0; }
protected:
    std::int8_t connect_next(hal::node&, std::uint32_t, std::uint32_t) override { return 0; }
    std::int8_t disconnect_next(hal::node&, std::uint32_t, std::uint32_t) override { return 0; }
};
class encoder final : public hal::hal_venc {
public:
    encoder() : hal_venc(1, 1) {}
    unsigned starts = 0, stops = 0;
    int set_config(const hal::venc_config& c) override { update_config(c); return 0; }
    std::int8_t init() override { return 0; }
    std::int8_t deinit() override { return 0; }
    std::int8_t start() override { ++starts; return 0; }
    std::int8_t stop() override { ++stops; return 0; }
protected:
    std::int8_t connect_next(hal::node&, std::uint32_t, std::uint32_t) override { return 0; }
    std::int8_t disconnect_next(hal::node&, std::uint32_t, std::uint32_t) override { return 0; }
};
class microphone final : public hal::hal_audio_capture {
public:
    hal::audio_config config;
    unsigned starts = 0, stops = 0;
    int set_config(const hal::audio_config& c) override { config = c; return 0; }
    int get_config(hal::audio_config& c) const override { c = config; return 0; }
    int capture_status() const override { return 0; }
    std::int8_t init() override { return 0; }
    std::int8_t deinit() override { return 0; }
    std::int8_t start() override { ++starts; return 0; }
    std::int8_t stop() override { ++stops; return 0; }
protected:
    std::int8_t connect_next(hal::node&, std::uint32_t, std::uint32_t) override { return 0; }
    std::int8_t disconnect_next(hal::node&, std::uint32_t, std::uint32_t) override { return 0; }
};
class recorder final : public hal::hal_av_recorder {
public:
    hal::av_recorder_config config;
    bool fail_start = false;
    int configure(const hal::av_recorder_config& c) override { config = c; return 0; }
    hal::av_recording_status recording_status() const override { return {}; }
    std::int8_t init() override { return 0; }
    std::int8_t deinit() override { return 0; }
    std::int8_t start() override { return fail_start ? hal::CONTROL_IO_ERROR : 0; }
    std::int8_t stop() override { return 0; }
};
class factory final : public hal::node_factory {
public:
    std::shared_ptr<recorder> sink;
    bool fail = false;
    int query_node_support(hal::HW_TYPE, hal::node_id) const override { return 0; }
protected:
    hal::node_creation_result create_node(hal::HW_TYPE type, hal::node_id) override {
        if (type == hal::HW_TYPE_AV_RECORDER) { sink = std::make_shared<recorder>(); sink->fail_start = fail; return {0, sink}; }
        if (type == hal::HW_TYPE_AUDIO_CAPTURE) { return {0, std::make_shared<microphone>()}; }
        return {hal::CONTROL_UNSUPPORTED, nullptr};
    }
};
}
int main()
{
    factory f; hal::pipeline graph; check(graph.init() == 0);
    check(graph.prepare_av_recording(f, "/unused.mp4", {}) == hal::CONTROL_INVALID_STATE);
    auto source = std::make_shared<plain>(0, 1), isp = std::make_shared<plain>(1, 2), scl = std::make_shared<plain>(1, 1);
    auto venc = std::make_shared<encoder>(); auto mic = std::make_shared<microphone>();
    check(graph.prepare_feature("uvc", [&](hal::pipeline::resource_request& r) {
        check(r.acquire_node(hal::HW_TYPE_SENSOR, 0, [&] { return hal::node_creation_result{0, source}; }) == 0);
        check(r.acquire_node(hal::HW_TYPE_ISP, 0, [&] { return hal::node_creation_result{0, isp}; }) == 0);
        check(r.acquire_node(hal::HW_TYPE_SCL, 1, [&] { return hal::node_creation_result{0, scl}; }) == 0);
        check(r.acquire_node(hal::HW_TYPE_VENC, 0, [&] { return hal::node_creation_result{0, venc}; }) == 0);
        check(r.connect(hal::HW_TYPE_SENSOR, 0, 0, hal::HW_TYPE_ISP, 0, 0) == 0);
        check(r.connect(hal::HW_TYPE_ISP, 0, 1, hal::HW_TYPE_SCL, 1, 0) == 0);
        return r.connect(hal::HW_TYPE_SCL, 1, 0, hal::HW_TYPE_VENC, 0, 0);
    }) == 0);
    check(graph.start_feature("uvc") == 0);
    check(graph.prepare_feature("uac", [&](hal::pipeline::resource_request& r) {
        return r.acquire_node(hal::HW_TYPE_AUDIO_CAPTURE, 0, [&] { return hal::node_creation_result{0, mic}; });
    }) == 0 && graph.start_feature("uac") == 0);
    hal::audio_config mono; mono.channels = 1;
    check(graph.prepare_av_recording(f, "/unused.mp4", mono) == hal::CONTROL_RESOURCE_BUSY);
    check(!graph.get_feature_status("board_recording").exists);
    auto config = hal::venc_config{}; venc->get_config(config); const auto expected = config;
    config.codec = hal::video_codec::MJPEG; venc->set_config(config);
    check(graph.prepare_av_recording(f, "/unused.mp4", {}) == hal::CONTROL_UNSUPPORTED);
    venc->set_config(expected);
    check(graph.prepare_av_recording(f, "/unused.mp4", {}) == 0);
    check(f.sink->config.video.width == expected.width && f.sink->config.video.bitrate_bps == expected.bitrate_bps);
    check(graph.start_feature("board_recording") == 0 && venc->starts == 1 && mic->starts == 1);
    check(graph.release_feature("board_recording") == 0 && venc->stops == 0 && mic->stops == 0 && source->stops == 0);
    check(graph.get_feature_status("uvc").running && graph.get_feature_status("uac").running);
    f.fail = true;
    check(graph.prepare_av_recording(f, "/unused.mp4", {}) == 0);
    check(graph.start_feature("board_recording") == hal::CONTROL_IO_ERROR);
    check(graph.release_feature("board_recording") == 0 && venc->stops == 0 && mic->stops == 0);
    check(graph.release_feature("uvc") == 0 && venc->stops == 1 && source->stops == 1);
    check(graph.release_feature("uac") == 0 && mic->stops == 1);
    check(graph.deinit() == 0);
    return 0;
}

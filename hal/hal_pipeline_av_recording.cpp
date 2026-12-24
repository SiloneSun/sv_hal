#include "hal_pipeline.h"
#include "hal_node_factory.h"
#include "hal_av_recorder.h"
namespace hal {
namespace {
constexpr const char* kFeature = "board_recording";
constexpr node_id kId = 0, kVideoSclId = 1;
constexpr std::uint32_t kVideoIspOutput = 1, kSourceOutput = 0, kNodeInput = 0;
constexpr std::uint32_t kSclOutput = 0, kEncoderOutput = 0, kPcmOutput = 0;
constexpr std::uint32_t kRecorderVideoInput = 0, kRecorderAudioInput = 1;
std::int8_t prepare_av(pipeline::resource_request& resources, pipeline& graph, node_factory& factory,
    const std::string& path, const audio_config& config)
{
    // 引用整条源路径，保护运行申请；规格/绑定完全复用UVC，不另起编码器。
    for (const auto type : {HW_TYPE_SENSOR, HW_TYPE_ISP, HW_TYPE_SCL, HW_TYPE_VENC}) {
        const node_id id = type == HW_TYPE_SCL ? kVideoSclId : kId;
        const auto existing = graph.get_node(type, id);
        if (!existing) { return CONTROL_INVALID_STATE; }
        const auto status = resources.acquire_node(type, id, [existing] { return node_creation_result{CONTROL_OK, existing}; });
        if (status) { return status; }
    }
    auto status = resources.connect(HW_TYPE_SENSOR, kId, kSourceOutput, HW_TYPE_ISP, kId, kNodeInput);
    if (!status) { status = resources.connect(HW_TYPE_ISP, kId, kVideoIspOutput, HW_TYPE_SCL, kVideoSclId, kNodeInput); }
    if (!status) { status = resources.connect(HW_TYPE_SCL, kVideoSclId, kSclOutput, HW_TYPE_VENC, kId, kNodeInput); }
    if (status) { return status; }
    const auto encoder = std::dynamic_pointer_cast<hal_venc>(graph.get_node(HW_TYPE_VENC, kId));
    av_recorder_config settings; settings.path = path; settings.audio = config;
    if (!encoder) { return CONTROL_UNSUPPORTED; }
    const int queried = encoder->get_config(settings.video);
    if (queried) { return static_cast<std::int8_t>(queried); }
    if (settings.video.codec != video_codec::H264) { return CONTROL_UNSUPPORTED; }
    status = resources.acquire_node(HW_TYPE_AUDIO_CAPTURE, kId, [&factory, config] {
        auto created = factory.create_hal_adaptor(HW_TYPE_AUDIO_CAPTURE, kId);
        if (created.status) { return created; }
        const auto capture = std::dynamic_pointer_cast<hal_audio_capture>(created.value);
        const int result = capture ? capture->set_config(config) : CONTROL_UNSUPPORTED;
        return node_creation_result{result, result ? nullptr : created.value};
    });
    if (status) { return status; }
    const auto capture = std::dynamic_pointer_cast<hal_audio_capture>(graph.get_node(HW_TYPE_AUDIO_CAPTURE, kId));
    audio_config actual;
    if (!capture) { return CONTROL_UNSUPPORTED; }
    const int audio_status = capture->get_config(actual);
    if (audio_status) { return static_cast<std::int8_t>(audio_status); }
    if (!same_audio_config(actual, config)) { return CONTROL_RESOURCE_BUSY; }
    status = resources.acquire_node(HW_TYPE_AV_RECORDER, kId, [&factory, settings] {
        auto created = factory.create_hal_adaptor(HW_TYPE_AV_RECORDER, kId);
        if (created.status) { return created; }
        const auto sink = std::dynamic_pointer_cast<hal_av_recorder>(created.value);
        const int result = sink ? sink->configure(settings) : CONTROL_UNSUPPORTED;
        return node_creation_result{result, result ? nullptr : created.value};
    });
    if (status) { return status; }
    status = resources.connect(HW_TYPE_VENC, kId, kEncoderOutput, HW_TYPE_AV_RECORDER, kId, kRecorderVideoInput);
    if (!status) { status = resources.connect(HW_TYPE_AUDIO_CAPTURE, kId, kPcmOutput, HW_TYPE_AV_RECORDER, kId, kRecorderAudioInput); }
    return status;
}
}
int pipeline::prepare_av_recording(node_factory& factory, const std::string& path, const audio_config& config)
{
    control_lock lock(*this);
    if (!lock.owns_lock()) { return CONTROL_WOULD_BLOCK; }
    if (!m_initialized || m_reconfiguration || path.empty() || m_features.count(kFeature)) { return CONTROL_INVALID_STATE; }
    if (!valid_audio_config(config)) { return CONTROL_UNSUPPORTED; }
    const auto uvc = m_features.find("uvc");
    if (uvc == m_features.end() || !uvc->second.running || uvc->second.runtime_failed || uvc->second.cleanup_status) {
        return CONTROL_INVALID_STATE;
    }
    return prepare_feature_inner(kFeature, [&](resource_request& resources) { return prepare_av(resources, *this, factory, path, config); });
}
}

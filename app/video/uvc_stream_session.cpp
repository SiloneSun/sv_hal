#include "uvc_stream_session.h"
#include <utility>
namespace sx_app {
namespace {
constexpr const char* kUvcFeature = "uvc";
constexpr hal::node_id kUvcEncoderId = 0;
}
uvc_stream_session::uvc_stream_session(hal::node_factory& factory, hal::pipeline& pipeline)
    : m_factory(factory), m_pipeline(pipeline) {}
int uvc_stream_session::resolve(const hal::uvc_stream_config& config, hal::uvc_stream_preparation& context)
{
    return m_pipeline.resolve_uvc_stream(m_factory, config, context);
}
void uvc_stream_session::select(const hal::uvc_stream_config& config)
{
    m_config = config;
    return;
}
int uvc_stream_session::prepare(hal::uvc_stream_preparation&& context)
{
    hal::uvc_stream_pipeline_result prepared;
    const int status = m_pipeline.prepare_uvc_stream(std::move(context), prepared);
    if (status == hal::CONTROL_OK) {
        const auto& encoder = prepared.encoder;
        m_config = {encoder.codec, encoder.width, encoder.height, encoder.fps_num, encoder.fps_den};
        m_ready = true;
        m_failed = false;
    }
    return status;
}
int uvc_stream_session::start()
{
    if (!m_ready || m_failed) { return hal::CONTROL_INVALID_STATE; }
    const int status = m_pipeline.start_feature(kUvcFeature);
    if (status != hal::CONTROL_OK && status != hal::CONTROL_WOULD_BLOCK) { m_failed = true; }
    return status;
}
int uvc_stream_session::release_resources()
{
    return m_pipeline.release_feature(kUvcFeature);
}
void uvc_stream_session::complete_release()
{
    m_ready = false;
    m_failed = false;
    return;
}
int uvc_stream_session::request_keyframe()
{
    if (!m_ready || !m_pipeline.get_feature_status(kUvcFeature).running) { return hal::CONTROL_INVALID_STATE; }
    const auto encoder = std::dynamic_pointer_cast<hal::hal_venc>(m_pipeline.get_node(hal::HW_TYPE_VENC, kUvcEncoderId));
    return encoder ? encoder->request_keyframe() : hal::CONTROL_INVALID_STATE;
}
uvc_media_status uvc_stream_session::status() const
{
    const auto feature = m_pipeline.get_feature_status(kUvcFeature);
    uvc_media_status result;
    if (m_ready) { result.config = m_config; }
    result.resources_ready = m_ready && feature.prepared;
    result.running = feature.running;
    result.resources_present = feature.exists;
    result.runtime_active = feature.runtime_active;
    result.cleanup_status = feature.cleanup_status;
    result.cleanup_required = feature.exists && (!result.resources_ready || m_failed ||
        feature.runtime_failed || feature.cleanup_status != hal::CONTROL_OK);
    return result;
}
}

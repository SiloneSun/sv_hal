#include "uvc_service.h"
#include <utility>
#include "utils/logging.h"
namespace sx_app {
uvc_service::uvc_service(hal::node_factory& factory, hal::pipeline& pipeline,
    std::unique_ptr<hal::uvc_device> device, uvc_protocol_creator creator)
    : m_stream(factory, pipeline), m_device(std::move(device)), m_creator(creator) {}
uvc_service::~uvc_service() = default;
int uvc_service::prepareUvc(application_control& application, const std::string& path)
{
    if (m_protocol && m_application != &application) { return hal::CONTROL_INVALID_STATE; }
    if (!m_protocol) {
        if (!m_creator) { return hal::CONTROL_UNSUPPORTED; }
        m_protocol = m_creator(application, std::move(m_device));
        if (!m_protocol) { return hal::CONTROL_CREATION_FAILED; }
        m_application = &application;
    }
    return m_protocol->prepareUvc(path);
}
int uvc_service::preparation_status() const
{ return m_protocol ? m_protocol->preparation_status() : hal::CONTROL_INVALID_STATE; }
void uvc_service::beginReleaseUvc() { if (m_protocol) { m_protocol->beginReleaseUvc(); } return; }
int uvc_service::releaseUvc() { return m_protocol ? m_protocol->releaseUvc() : hal::CONTROL_OK; }
int uvc_service::abortProtocol()
{
    if (!m_protocol) { return hal::CONTROL_OK; }
    int status = hal::CONTROL_OK;
    try { m_protocol->beginReleaseUvc(); } catch (...) { status = hal::CONTROL_INVALID_STATE; }
    int released = hal::CONTROL_INVALID_STATE;
    try { released = m_protocol->abort(); } catch (...) { released = hal::CONTROL_INVALID_STATE; }
    return status != hal::CONTROL_OK ? status : released;
}
uvc_protocol_scope::~uvc_protocol_scope()
{
    if (m_active && m_service.abortProtocol() != hal::CONTROL_OK) {
        SV_LOG_ERROR("uvc", "UVC protocol scope cleanup failed");
    }
}
void uvc_service::tick() { if (m_protocol) { m_protocol->tick(); } return; }
void uvc_service::wait_for_work(std::chrono::milliseconds interval)
{ if (m_protocol) { m_protocol->wait_for_work(interval); } return; }
bool uvc_service::settled() const { return !m_protocol || m_protocol->settled(); }
int uvc_service::cleanup_status() const { return m_protocol ? m_protocol->cleanup_status() : hal::CONTROL_OK; }
int uvc_service::resolveStream(const hal::uvc_stream_config& config, hal::uvc_stream_preparation& context)
{ return m_stream.resolve(config, context); }
int uvc_service::prepareStream(hal::uvc_stream_preparation&& context) { return m_stream.prepare(std::move(context)); }
int uvc_service::startStream() { return m_stream.start(); }
int uvc_service::releaseStreamResources() { return m_stream.release_resources(); }
int uvc_service::requestKeyframe() { return m_stream.request_keyframe(); }
void uvc_service::selectStream(const hal::uvc_stream_config& config) { m_stream.select(config); return; }
void uvc_service::completeStreamRelease() { m_stream.complete_release(); return; }
uvc_media_status uvc_service::streamStatus() const { return m_stream.status(); }
bool uvc_service::streamSelected() const { return m_stream.selected(); }
bool uvc_service::streamFailed() const { return m_stream.failed(); }
hal::uvc_stream_config uvc_service::streamConfig() const { return m_stream.selected_config(); }
}

#include "uac_service.h"
#include "app/control/application_control.h"
#include "utils/logging.h"
#include <utility>
namespace sx_app {
namespace {
constexpr std::size_t kQueueCapacity = 8;
constexpr std::size_t kResultCapacity = 64;
}
uac_service::uac_service(hal::node_factory& factory, hal::pipeline& graph, std::unique_ptr<hal::uac_device> device)
    : factory(factory), graph(graph), device(std::move(device)), control_thread(std::this_thread::get_id())
{ cached.supported = bool(this->device); }
uac_service::~uac_service()
{
    try { release(); } catch (...) { SV_LOG_ERROR("uac", "Service destructor cleanup failed"); }
}
uac_service_scope::~uac_service_scope()
{
    try { if (service.release()) { SV_LOG_ERROR("uac", "Service scope cleanup incomplete"); } }
    catch (...) { SV_LOG_ERROR("uac", "Service scope cleanup exception"); }
}
int uac_service::prepare(application_control& app, const hal::audio_config& config)
{
    if (std::this_thread::get_id() != control_thread) { return hal::CONTROL_INVALID_STATE; }
    if (!device) { return hal::CONTROL_UNSUPPORTED; }
    if (!hal::valid_audio_config(config)) { return hal::CONTROL_UNSUPPORTED; }
    if (graph.get_feature_status("uac").exists) { return hal::CONTROL_INVALID_STATE; }
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (!closing) { return application == &app && hal::same_audio_config(cached.config, config) ? 0 : hal::CONTROL_INVALID_STATE; }
        application = &app; closing = false; cached.config = config; cached.accepting = true;
    }
    const int status = device->prepare(*this, config);
    if (status) { release(); }
    publish(status); return status;
}
uac_submission uac_service::submit(const uac_command& command)
{
    std::lock_guard<std::mutex> lock(mutex);
    if (!device) { return {}; }
    if (closing) { return {hal::CONTROL_INVALID_STATE, 0}; }
    if (command.operation != uac_operation::start && command.operation != uac_operation::stop) { return {hal::CONTROL_INVALID_ARGUMENT, 0}; }
    if (command.operation == uac_operation::start && !hal::same_audio_config(command.config, cached.config)) { return {hal::CONTROL_UNSUPPORTED, 0}; }
    if (pending.size() >= kQueueCapacity || next_id == 0) { return {hal::CONTROL_WOULD_BLOCK, 0}; }
    const auto id = next_id++;
    results.emplace(id, uac_result{id, false, hal::CONTROL_WOULD_BLOCK});
    try { pending.push_back({id, command}); }
    catch (...) { results.erase(id); throw; }
    while (results.size() > kResultCapacity && results.begin()->second.completed) { results.erase(results.begin()); }
    return {0, id};
}
std::optional<uac_result> uac_service::query(std::uint64_t id) const
{
    std::lock_guard<std::mutex> lock(mutex);
    const auto found = results.find(id);
    return found == results.end() ? std::optional<uac_result>{} : found->second;
}
uac_snapshot uac_service::snapshot() const { std::lock_guard<std::mutex> lock(mutex); return cached; }
int uac_service::start_media(const hal::audio_config& config)
{
    const int prepared = graph.prepare_uac(factory, config);
    if (prepared) { return prepared; }
    const int started = graph.start_feature("uac");
    if (started) { graph.release_feature("uac"); }
    return started;
}
int uac_service::release_media() { return graph.release_feature("uac"); }
void uac_service::publish(int status)
{
    const auto feature = graph.get_feature_status("uac");
    hal::audio_stream_status stream;
    const auto capture = std::dynamic_pointer_cast<hal::hal_audio_capture>(graph.get_node(hal::HW_TYPE_AUDIO_CAPTURE, hal::kDefaultNodeId));
    const auto sink = std::dynamic_pointer_cast<hal::hal_uac_sink>(graph.get_node(hal::HW_TYPE_UAC_SINK, hal::kDefaultNodeId));
    if (sink) { stream = sink->stream_status(); }
    if (capture) { stream.capture_status = capture->capture_status(); }
    const int preparation = device ? device->preparation_status() : hal::CONTROL_UNSUPPORTED;
    std::lock_guard<std::mutex> lock(mutex);
    cached.preparation_status = preparation; cached.prepared = !closing && preparation == 0;
    cached.running = feature.running; cached.cleanup_required = feature.exists && (!feature.prepared || feature.runtime_failed || feature.cleanup_status != 0);
    cached.stream = stream;
    if (status) { cached.last_status = status; }
    return;
}
void uac_service::tick()
{
    if (std::this_thread::get_id() != control_thread) { return; }
    std::optional<std::pair<std::uint64_t, uac_command>> work;
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (!closing && !pending.empty()) { work = pending.front(); pending.pop_front(); }
    }
    if (work) {
        int status = hal::CONTROL_INVALID_STATE;
        try { status = work->second.operation == uac_operation::start ? start_media(work->second.config) : release_media(); }
        catch (...) { status = hal::CONTROL_INVALID_STATE; }
        { std::lock_guard<std::mutex> lock(mutex); results.at(work->first) = {work->first, true, status}; cached.last_status = status; changed.notify_all(); }
        SV_LOG_INFO("uac", "App audio command completed: id=%llu operation=%s status=%d", static_cast<unsigned long long>(work->first), work->second.operation == uac_operation::start ? "start" : "stop", status);
    }
    if (device) {
        const int transport = device->preparation_status();
        if (transport != 0 && transport != hal::CONTROL_WOULD_BLOCK && graph.get_feature_status("uac").exists) {
            const int cleaned = release_media();
            if (cleaned) { SV_LOG_ERROR("uac", "Audio cleanup pending: status=%d", cleaned); }
            publish(transport); return;
        }
    }
    publish(0);
    const auto state = snapshot();
    if (state.running && state.stream.capture_status) {
        SV_LOG_ERROR("uac", "Capture failed; stopping UAC: status=%d", state.stream.capture_status);
        const int cleaned = release(); publish(state.stream.capture_status);
        if (cleaned) { SV_LOG_ERROR("uac", "Capture failure cleanup pending: status=%d", cleaned); }
    } else if (state.running && std::chrono::steady_clock::now() >= next_statistics) {
        SV_LOG_INFO("uac", "PCM statistics: received=%llu sent_frames=%llu dropped=%llu capture_status=%d",
            static_cast<unsigned long long>(state.stream.received_packets), static_cast<unsigned long long>(state.stream.sent_frames),
            static_cast<unsigned long long>(state.stream.dropped_packets), state.stream.capture_status);
        next_statistics = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    }
    return;
}
int uac_service::call_app(const uac_command& command)
{
    application_control* app;
    { std::lock_guard<std::mutex> lock(mutex); if (closing) { return hal::CONTROL_INVALID_STATE; } app = application; }
    const auto accepted = app->submit(command);
    if (accepted.status) { return accepted.status; }
    for (;;) {
        { std::lock_guard<std::mutex> lock(mutex); if (closing) { return hal::CONTROL_INVALID_STATE; } }
        const auto result = app->query_uac_command_result(accepted.id);
        if (!result) { return hal::CONTROL_INVALID_STATE; }
        if (result->completed) { return result->status; }
        std::unique_lock<std::mutex> lock(mutex);
        changed.wait_for(lock, std::chrono::milliseconds(5), [&] { return closing; });
    }
}
int uac_service::start_audio(const hal::audio_config& config) { return call_app({uac_operation::start, config}); }
int uac_service::stop_audio() { return call_app({uac_operation::stop, {}}); }
int uac_service::release()
{
    if (std::this_thread::get_id() != control_thread) { return hal::CONTROL_INVALID_STATE; }
    {
        std::lock_guard<std::mutex> lock(mutex);
        closing = true; cached.accepting = false;
        for (auto& work : pending) { results.at(work.first) = {work.first, true, hal::CONTROL_INVALID_STATE}; }
        pending.clear(); changed.notify_all();
    }
    int transport = 0;
    if (device) { device->request_release(); transport = device->release(); }
    const int media = release_media();
    application = nullptr; publish(transport ? transport : media);
    return transport ? transport : media;
}
}

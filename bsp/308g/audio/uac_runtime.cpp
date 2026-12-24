// 参考公共SDK ss_uac.c的PCM Playback Rate及PCM_OUT传输机制；不复用示例的MIC生命周期。
#include "uac_runtime.h"
#include "utils/logging.h"
#include <utility>
#include "pcm.h"
#include "mixer.h"
#include <sound/asound.h>
#include <sys/ioctl.h>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>
namespace bsp_308g {
namespace {
constexpr std::size_t kQueuePackets = 8;
constexpr std::size_t kMaxPacketBytes = 8192;
constexpr unsigned kPeriodFrames = 1024;
constexpr unsigned kPeriodCount = 4;
constexpr auto kTick = std::chrono::milliseconds(5);
constexpr auto kDiscovery = std::chrono::milliseconds(250);
}
struct uac_runtime::implementation {
    mutable std::mutex mutex;
    std::condition_variable changed;
    std::mutex write_mutex;
    std::thread worker;
    std::atomic<bool> exiting{true};
    std::atomic<int> prepared{hal::CONTROL_INVALID_STATE};
    hal::uac_event_handler* handler = nullptr;
    hal::audio_config config;
    bool accepting = false;
    std::deque<std::vector<std::uint8_t>> packets;
    hal::audio_stream_status statistics;
    void wait(std::chrono::milliseconds duration)
    { std::unique_lock<std::mutex> lock(mutex); changed.wait_for(lock, duration, [&] { return exiting.load(); }); return; }
    int find_card(struct mixer*& mixer_handle)
    {
        const char* override = std::getenv("SV_HAL_UAC_CARD");
        unsigned first = 0, end = 16;
        if (override && *override) {
            char* tail = nullptr; errno = 0;
            const unsigned long number = std::strtoul(override, &tail, 10);
            if (errno || *tail || number >= end) { return -1; }
            first = static_cast<unsigned>(number); end = first + 1;
        }
        for (unsigned card = first; card < end; ++card) {
            auto* candidate = mixer_open(card);
            if (candidate && mixer_get_ctl_by_name(candidate, "PCM Playback Rate")) { mixer_handle = candidate; return static_cast<int>(card); }
            if (candidate) { mixer_close(candidate); }
        }
        return -1;
    }
    void run()
    {
        struct mixer* mixer_handle = nullptr;
        struct pcm* output = nullptr;
        bool active = false;
        int card = -1;
        std::vector<std::uint8_t> pending;
        std::size_t offset = 0;
        try {
            while (!exiting.load()) {
                if (!mixer_handle) {
                    card = find_card(mixer_handle);
                    if (card < 0) { wait(kDiscovery); continue; }
                    prepared = hal::CONTROL_OK;
                    SV_LOG_INFO("uac", "Framework prepared: card=%d device=0 rate=%u channels=%u S16_LE", card, config.sample_rate, config.channels);
                }
                auto* rate_control = mixer_get_ctl_by_name(mixer_handle, "PCM Playback Rate");
                const int rate = rate_control ? mixer_ctl_get_value(rate_control, 0) : -1;
                if (rate < 0) {
                    SV_LOG_ERROR("uac", "Gadget mixer unavailable: card=%d status=%d", card, rate);
                    if (output) { pcm_close(output); output = nullptr; }
                    if (active) {
                        const int stopped = handler->stop_audio(); active = false;
                        if (stopped) { prepared = stopped; break; }
                    }
                    mixer_close(mixer_handle); mixer_handle = nullptr; prepared = hal::CONTROL_WOULD_BLOCK;
                    pending.clear(); offset = 0; wait(kDiscovery); continue;
                }
                if (active && rate != static_cast<int>(config.sample_rate)) {
                    if (output) { pcm_close(output); output = nullptr; }
                    const int stopped = handler->stop_audio(); active = false;
                    pending.clear(); offset = 0;
                    SV_LOG_INFO("uac", "Host capture stopped: status=%d", stopped);
                    if (stopped) { prepared = stopped; break; }
                }
                if (!active && rate == static_cast<int>(config.sample_rate)) {
                    const int started = handler->start_audio(config);
                    if (started) {
                        SV_LOG_ERROR("uac", "Audio feature start failed: status=%d", started);
                        // 失败交App保留/清理申请；不自动重放执行结果不明的请求。
                        prepared = started; break;
                    }
                    active = true;
                    pcm_config pcm_configuration{};
                    pcm_configuration.channels = config.channels; pcm_configuration.rate = config.sample_rate;
                    pcm_configuration.period_size = kPeriodFrames; pcm_configuration.period_count = kPeriodCount;
                    pcm_configuration.format = PCM_FORMAT_S16_LE; pcm_configuration.start_threshold = kPeriodFrames;
                    pcm_configuration.stop_threshold = kPeriodFrames * kPeriodCount;
                    output = pcm_open(static_cast<unsigned>(card), 0, PCM_OUT | PCM_NONBLOCK, &pcm_configuration);
                    if (!output || !pcm_is_ready(output) || pcm_prepare(output) != 0) {
                        SV_LOG_ERROR("uac", "Gadget PCM open failed: %s", output ? pcm_get_error(output) : "no handle");
                        prepared = hal::CONTROL_IO_ERROR; break;
                    }
                    SV_LOG_INFO("uac", "Host capture started: %uHz channels=%u", config.sample_rate, config.channels);
                }
                if (rate > 0 && rate != static_cast<int>(config.sample_rate)) {
                    prepared = hal::CONTROL_UNSUPPORTED;
                    SV_LOG_ERROR("uac", "Host rate %d differs from configured %uHz", rate, config.sample_rate); break;
                }
                bool enabled = false;
                {
                    std::lock_guard<std::mutex> lock(mutex); enabled = accepting;
                    if (!enabled) { pending.clear(); offset = 0; }
                    else if (pending.empty() && !packets.empty()) { pending = std::move(packets.front()); packets.pop_front(); offset = 0; }
                }
                if (active && enabled && output && !pending.empty()) {
                    // 与stop_sink同步，stop返回后不得再交付上一轮PCM。
                    std::lock_guard<std::mutex> writing(write_mutex);
                    { std::lock_guard<std::mutex> lock(mutex); enabled = accepting; }
                    if (!enabled) { pending.clear(); offset = 0; continue; }
                    // SDK的pcm_writei首次写入固定返回0，无法表达部分写；直接检查ALSA x.result。
                    snd_xferi transfer{};
                    transfer.buf = pending.data() + offset;
                    transfer.frames = (pending.size() - offset) / (config.channels * 2);
                    const int written = ioctl(pcm_get_file_descriptor(output), SNDRV_PCM_IOCTL_WRITEI_FRAMES, &transfer);
                    if (written == 0 && transfer.result > 0 && static_cast<std::size_t>(transfer.result) <= transfer.frames) {
                        offset += static_cast<std::size_t>(transfer.result) * config.channels * 2;
                        { std::lock_guard<std::mutex> lock(mutex); statistics.sent_frames += transfer.result; }
                        if (offset == pending.size()) { pending.clear(); offset = 0; }
                    } else if (written < 0 && (errno == EPIPE || errno == ESTRPIPE)) {
                        if (ioctl(pcm_get_file_descriptor(output), SNDRV_PCM_IOCTL_PREPARE) < 0) { prepared = hal::CONTROL_IO_ERROR; break; }
                    } else if (written < 0 && errno != EAGAIN && errno != EINTR) {
                        SV_LOG_ERROR("uac", "Gadget PCM write failed: errno=%d", errno);
                        prepared = hal::CONTROL_IO_ERROR; break;
                    }
                }
                wait(kTick);
            }
        } catch (...) { prepared = hal::CONTROL_IO_ERROR; SV_LOG_ERROR("uac", "Audio transport worker failed"); }
        if (output) { pcm_close(output); }
        if (mixer_handle) { mixer_close(mixer_handle); }
        // 错误由App主线程tick观察并释放媒体；退出不再同步提交App请求，避免join互等。
        { std::lock_guard<std::mutex> lock(mutex); statistics.transport_status = prepared.load() == hal::CONTROL_OK ? 0 : prepared.load(); accepting = false; packets.clear(); }
        return;
    }
};
uac_runtime::uac_runtime() : impl(std::make_unique<implementation>()) {}
uac_runtime::~uac_runtime() { release(); }
int uac_runtime::prepare(hal::uac_event_handler& handler, const hal::audio_config& config)
{
    if (!hal::valid_audio_config(config)) { return hal::CONTROL_UNSUPPORTED; }
    if (impl->worker.joinable()) { return hal::CONTROL_INVALID_STATE; }
    impl->handler = &handler; impl->config = config; impl->statistics = {}; impl->exiting = false;
    impl->prepared = hal::CONTROL_WOULD_BLOCK;
    SV_LOG_INFO("uac", "Waiting for gadget sound card: %uHz channels=%u S16_LE", config.sample_rate, config.channels);
    try { impl->worker = std::thread(&implementation::run, impl.get()); }
    catch (...) { impl->exiting = true; impl->prepared = hal::CONTROL_NO_MEMORY; return hal::CONTROL_NO_MEMORY; }
    return 0;
}
int uac_runtime::preparation_status() const { return impl->prepared.load(); }
void uac_runtime::request_release() { impl->exiting = true; impl->changed.notify_all(); return; }
int uac_runtime::release()
{
    request_release();
    if (impl->worker.joinable()) { impl->worker.join(); }
    impl->handler = nullptr; return 0;
}
int uac_runtime::configure_sink(const hal::audio_config& config)
{
    std::lock_guard<std::mutex> lock(impl->mutex);
    return hal::same_audio_config(config, impl->config) ? 0 : hal::CONTROL_RESOURCE_BUSY;
}
int uac_runtime::start_sink()
{
    std::lock_guard<std::mutex> lock(impl->mutex);
    if (impl->exiting.load()) { return hal::CONTROL_INVALID_STATE; }
    impl->packets.clear(); impl->accepting = true; return 0;
}
int uac_runtime::stop_sink()
{
    std::lock_guard<std::mutex> writing(impl->write_mutex);
    std::lock_guard<std::mutex> lock(impl->mutex);
    impl->accepting = false; impl->packets.clear(); return 0;
}
hal::audio_stream_status uac_runtime::stream_status() const
{ std::lock_guard<std::mutex> lock(impl->mutex); return impl->statistics; }
void uac_runtime::receive_pcm(const std::uint8_t* data, std::size_t bytes)
{
    std::lock_guard<std::mutex> lock(impl->mutex);
    if (!impl->accepting) { return; }
    if (!data || !bytes || bytes > kMaxPacketBytes || bytes % (impl->config.channels * 2)) { ++impl->statistics.dropped_packets; return; }
    if (impl->packets.size() == kQueuePackets) { impl->packets.pop_front(); ++impl->statistics.dropped_packets; }
    impl->packets.emplace_back(data, data + bytes); ++impl->statistics.received_packets;
    impl->changed.notify_all(); return;
}
}

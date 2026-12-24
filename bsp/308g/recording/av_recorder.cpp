#include "av_recorder.h"
#include "mp4_muxer.h"
#include "utils/logging.h"
#include "mi_sys.h"
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>
namespace bsp_308g {
namespace {
constexpr std::size_t kVideoPackets = 60, kAudioPackets = 32;
constexpr std::size_t kVideoBytes = 16 * 1024 * 1024, kAudioBytes = 256 * 1024;
constexpr auto kFirstFrameTimeout = std::chrono::seconds(5);
constexpr auto kStreamStallTimeout = std::chrono::seconds(3);
struct packet { std::vector<std::uint8_t> data; std::uint64_t pts; };
}
struct av_recorder::implementation {
    hal::av_recorder_config config;
    mutable std::mutex mutex;
    std::condition_variable changed;
    std::thread worker;
    bool accepting = false, stopping = false;
    std::uint64_t stop_pts = 0;
    std::chrono::steady_clock::time_point last_video_packet, last_audio_packet;
    std::deque<packet> video, audio;
    std::size_t video_bytes = 0, audio_bytes = 0;
    hal::av_recording_status state;
    void fail_locked(int error)
    {
        if (!state.error) { state.error = error; }
        state.state = hal::av_recording_state::failed;
        accepting = false; stopping = true; changed.notify_all();
        return;
    }
    void receive(const std::uint8_t* data, std::size_t bytes, std::uint64_t pts, bool is_video)
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (!accepting) { return; }
        auto& queue = is_video ? video : audio;
        auto& used = is_video ? video_bytes : audio_bytes;
        const auto max_bytes = is_video ? kVideoBytes : kAudioBytes;
        const auto max_packets = is_video ? kVideoPackets : kAudioPackets;
        if (!data || !bytes || !pts || bytes > max_bytes || queue.size() >= max_packets || used > max_bytes - bytes) {
            fail_locked(hal::CONTROL_IO_ERROR); return;
        }
        try { queue.push_back({std::vector<std::uint8_t>(data, data + bytes), pts}); used += bytes; }
        catch (...) { fail_locked(hal::CONTROL_NO_MEMORY); return; }
        (is_video ? last_video_packet : last_audio_packet) = std::chrono::steady_clock::now();
        changed.notify_one();
        return;
    }
    void run(mp4_muxer& muxer)
    {
        const auto deadline = std::chrono::steady_clock::now() + kFirstFrameTimeout;
        try {
        for (;;) {
            packet next; bool is_video = false;
            std::uint64_t cutoff = 0;
            {
                std::unique_lock<std::mutex> lock(mutex);
                changed.wait_for(lock, std::chrono::milliseconds(100), [&] { return stopping || !video.empty() || (muxer.ready() && !audio.empty()); });
                if (state.error) { break; }
                if (!stopping && (!state.video_frames || !state.audio_frames) && std::chrono::steady_clock::now() >= deadline) {
                    fail_locked(hal::CONTROL_TIMED_OUT); break;
                }
                if (!stopping && muxer.ready() && (std::chrono::steady_clock::now() - last_video_packet > kStreamStallTimeout ||
                    std::chrono::steady_clock::now() - last_audio_packet > kStreamStallTimeout)) {
                    fail_locked(hal::CONTROL_TIMED_OUT); break;
                }
                // 等首个IDR时保留有界PCM缓存，避免编码交付延迟造成音频开头缺失。
                if (!muxer.ready() && video.empty()) { if (stopping) { break; } else { continue; } }
                if (video.empty() && audio.empty()) { if (stopping) { break; } else { continue; } }
                is_video = !muxer.ready() || audio.empty() || (!video.empty() && video.front().pts <= audio.front().pts);
                auto& queue = is_video ? video : audio;
                next = std::move(queue.front()); queue.pop_front();
                (is_video ? video_bytes : audio_bytes) -= next.data.size();
                cutoff = stop_pts;
            }
            if (cutoff && next.pts > cutoff) { continue; }
            if (!is_video && cutoff) {
                const auto remaining = (cutoff - next.pts) * config.audio.sample_rate / 1000000;
                const auto frame_bytes = config.audio.channels * 2;
                if (remaining < next.data.size() / frame_bytes) { next.data.resize(remaining * frame_bytes); }
                if (next.data.empty()) { continue; }
            }
            const int result = is_video ? muxer.video(next.data.data(), next.data.size(), next.pts)
                : muxer.audio(next.data.data(), next.data.size(), next.pts);
            {
                std::lock_guard<std::mutex> lock(mutex);
                state.video_frames = muxer.video_frames(); state.audio_frames = muxer.audio_frames();
                if (result) { fail_locked(result); break; }
                if (muxer.ready() && !stopping) { state.state = hal::av_recording_state::recording; }
            }
        }
        } catch (...) {
            std::lock_guard<std::mutex> lock(mutex); fail_locked(hal::CONTROL_NO_MEMORY);
        }
        bool success;
        { std::lock_guard<std::mutex> lock(mutex); accepting = false; success = state.error == 0; }
        int closed;
        try { closed = muxer.close(success); }
        catch (...) { closed = hal::CONTROL_IO_ERROR; muxer.close(false); }
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (!state.error && closed) { state.error = closed; }
            state.video_frames = muxer.video_frames(); state.audio_frames = muxer.audio_frames();
            if (!state.error && (!state.video_frames || !state.audio_frames)) { state.error = hal::CONTROL_IO_ERROR; }
            state.state = state.error ? hal::av_recording_state::failed : hal::av_recording_state::completed;
            if (!state.error) { state.path = config.path; }
            state.active = false;
            video.clear(); audio.clear(); video_bytes = audio_bytes = 0;
            SV_LOG_INFO("recording", "MP4 closed: status=%d video=%llu audio=%llu path=%s", state.error,
                static_cast<unsigned long long>(state.video_frames), static_cast<unsigned long long>(state.audio_frames), state.path.c_str());
        }
        return;
    }
};
av_recorder::av_recorder() : impl(new implementation) {}
av_recorder::~av_recorder() { stop(); }
int av_recorder::configure(const hal::av_recorder_config& config)
{
    std::lock_guard<std::mutex> lock(impl->mutex);
    if (impl->worker.joinable() || impl->state.active) { return hal::CONTROL_INVALID_STATE; }
    if (config.video.codec != hal::video_codec::H264 || !hal::valid_audio_config(config.audio)) { return hal::CONTROL_UNSUPPORTED; }
    if (!config.video.width || !config.video.height || !config.video.fps_num || !config.video.fps_den || config.path.empty()) { return hal::CONTROL_INVALID_ARGUMENT; }
    impl->config = config; return hal::CONTROL_OK;
}
int av_recorder::start()
{
    auto& p = *impl;
    {
        std::lock_guard<std::mutex> lock(p.mutex);
        if (p.worker.joinable() || p.state.active || p.config.path.empty()) { return hal::CONTROL_INVALID_STATE; }
    }
    // 初始化可能访问磁盘，期间不持队列锁；入口保持关闭，UVC回调立即返回。
    auto muxer = std::make_shared<mp4_muxer>();
    const int result = muxer->open(p.config);
    if (result) { muxer->close(false); }
    std::unique_lock<std::mutex> lock(p.mutex);
    p.state = {}; p.state.path = p.config.path + ".part";
    if (result) {
        p.state.state = hal::av_recording_state::failed; p.state.error = result; return result;
    }
    p.state.file_created = true; p.state.active = true; p.state.state = hal::av_recording_state::waiting_keyframe;
    p.accepting = true; p.stopping = false; p.stop_pts = 0;
    p.last_video_packet = p.last_audio_packet = std::chrono::steady_clock::now();
    try { p.worker = std::thread([&p, muxer] { p.run(*muxer); return; }); }
    catch (...) { p.accepting = false; p.state.active = false; p.state.error = hal::CONTROL_NO_MEMORY; p.state.state = hal::av_recording_state::failed; lock.unlock(); muxer->close(false); return hal::CONTROL_NO_MEMORY; }
    SV_LOG_INFO("recording", "MP4 waiting for IDR: %ux%u fps=%u/%u audio=%uHz/%uch path=%s", p.config.video.width,
        p.config.video.height, p.config.video.fps_num, p.config.video.fps_den, p.config.audio.sample_rate, p.config.audio.channels, p.state.path.c_str());
    return hal::CONTROL_OK;
}
int av_recorder::stop()
{
    auto& p = *impl;
    {
        std::lock_guard<std::mutex> lock(p.mutex);
        if (!p.worker.joinable()) { return hal::CONTROL_OK; }
        MI_U64 cutoff = 0;
        if (p.accepting && (MI_SYS_GetCurPts(0, &cutoff) != MI_SUCCESS || !cutoff)) { p.fail_locked(hal::CONTROL_IO_ERROR); }
        p.accepting = false; p.stopping = true; p.stop_pts = cutoff;
        if (!p.state.error) { p.state.state = hal::av_recording_state::stopping; }
        p.changed.notify_all();
    }
    p.worker.join(); // 不持队列锁；上游回调看到accepting=false立即返回。
    return hal::CONTROL_OK;
}
hal::av_recording_status av_recorder::status() const
{ std::lock_guard<std::mutex> lock(impl->mutex); return impl->state; }
void av_recorder::receive_video(const std::uint8_t* p, std::size_t n, std::uint64_t pts)
{ impl->receive(p, n, pts, true); return; }
void av_recorder::receive_pcm(const std::uint8_t*, std::size_t)
{ std::lock_guard<std::mutex> lock(impl->mutex); if (impl->accepting) { impl->fail_locked(hal::CONTROL_INVALID_ARGUMENT); } return; }
void av_recorder::receive_pcm_at(const std::uint8_t* p, std::size_t n, std::uint64_t pts)
{ impl->receive(p, n, pts, false); return; }
}

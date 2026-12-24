// 只替换平台时钟和磁盘/AAC封装；实际运行生产版有界队列及工作线程。
#include "bsp/308g/recording/av_recorder.h"
#include "bsp/308g/recording/mp4_muxer.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <thread>
namespace {
void check(bool value) { if (!value) { std::abort(); } return; }
std::mutex gate_mutex;
std::condition_variable gate_changed;
bool block_writer = false, entered = false, allow_writer = false;
std::atomic<bool> fail_write{false}, published{false};
std::atomic<int> opened{0}, closed{0};
std::uint64_t first_video = 0, first_audio = 0;
void reset()
{
    std::lock_guard<std::mutex> lock(gate_mutex);
    block_writer = entered = allow_writer = false; fail_write = published = false;
    opened = closed = 0; first_video = first_audio = 0;
    return;
}
bool wait_frames(bsp_308g::av_recorder& recorder)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (std::chrono::steady_clock::now() < deadline) {
        const auto status = recorder.status();
        if (status.video_frames && status.audio_frames) { return true; }
        std::this_thread::yield();
    }
    return false;
}
hal::av_recorder_config config()
{
    hal::av_recorder_config value;
    value.video = {hal::video_codec::H264, 1920, 1080, 30, 1, hal::rate_control_mode::CBR, 2000000, 30};
    value.path = "/unused.mp4"; return value;
}
}
int MI_SYS_GetCurPts(unsigned, std::uint64_t* pts) { *pts = 10000000; return 0; }
namespace bsp_308g {
struct mp4_muxer::implementation { std::uint64_t videos = 0, audios = 0; };
mp4_muxer::mp4_muxer() : impl(new implementation) {}
mp4_muxer::~mp4_muxer() = default;
int mp4_muxer::open(const hal::av_recorder_config&) { ++opened; return 0; }
int mp4_muxer::video(const std::uint8_t*, std::size_t, std::uint64_t pts)
{
    {
        std::unique_lock<std::mutex> lock(gate_mutex);
        if (block_writer) { entered = true; gate_changed.notify_all(); gate_changed.wait(lock, [] { return allow_writer; }); }
    }
    if (fail_write) { return hal::CONTROL_IO_ERROR; }
    if (!impl->videos) { first_video = pts; }
    ++impl->videos; return 0;
}
int mp4_muxer::audio(const std::uint8_t*, std::size_t, std::uint64_t pts)
{ if (!impl->audios) { first_audio = pts; } ++impl->audios; return 0; }
int mp4_muxer::close(bool success) { ++closed; published = success; return 0; }
std::uint64_t mp4_muxer::video_frames() const { return impl->videos; }
std::uint64_t mp4_muxer::audio_frames() const { return impl->audios; }
bool mp4_muxer::ready() const { return impl->videos != 0; }
}
int main()
{
    const std::uint8_t bytes[16]{};
    {
        reset(); bsp_308g::av_recorder recorder;
        check(recorder.configure(config()) == 0);
        recorder.receive_video(bytes, sizeof(bytes), 1000000); check(opened == 0);
        check(recorder.start() == 0);
        // PCM先到不能在等待IDR时全部丢弃；保留原采集PTS交给muxer裁齐。
        recorder.receive_pcm_at(bytes, sizeof(bytes), 1000000);
        recorder.receive_video(bytes, sizeof(bytes), 1000100);
        check(wait_frames(recorder));
        check(recorder.stop() == 0 && published && closed == 1);
        const auto status = recorder.status();
        check(status.state == hal::av_recording_state::completed && !status.active && !status.error);
        check(first_video == 1000100 && first_audio == 1000000);
        recorder.receive_video(bytes, sizeof(bytes), 2000000);
        check(recorder.status().video_frames == status.video_frames && recorder.stop() == 0);
    }
    {
        reset(); bsp_308g::av_recorder recorder;
        check(recorder.configure(config()) == 0 && recorder.start() == 0);
        { std::lock_guard<std::mutex> lock(gate_mutex); block_writer = true; }
        recorder.receive_video(bytes, sizeof(bytes), 1000000);
        {
            std::unique_lock<std::mutex> lock(gate_mutex);
            check(gate_changed.wait_for(lock, std::chrono::seconds(2), [] { return entered; }));
        }
        // 磁盘线程被刻意阻塞；生产者仍能交付到队列满，不能等磁盘返回。
        std::atomic<bool> producer_done{false};
        std::thread producer([&] {
            for (unsigned i = 0; i < 100; ++i) { recorder.receive_video(bytes, sizeof(bytes), 1100000 + i * 33333ULL); }
            producer_done = true; return;
        });
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (!producer_done && std::chrono::steady_clock::now() < deadline) { std::this_thread::yield(); }
        check(producer_done); producer.join();
        check(recorder.status().error == hal::CONTROL_IO_ERROR);
        { std::lock_guard<std::mutex> lock(gate_mutex); allow_writer = true; gate_changed.notify_all(); }
        check(recorder.stop() == 0 && !published && closed == 1);
        check(recorder.status().state == hal::av_recording_state::failed);
    }
    {
        reset(); fail_write = true; bsp_308g::av_recorder recorder;
        check(recorder.configure(config()) == 0 && recorder.start() == 0);
        recorder.receive_video(bytes, sizeof(bytes), 1000000);
        check(recorder.stop() == 0 && !published && recorder.status().error == hal::CONTROL_IO_ERROR);
    }
    return 0;
}

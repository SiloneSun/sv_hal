// 参考see0115 sv_stream_demo/camera/sv_audio_in_mic.cpp及audio_hardware_config.h的V03内置MIC配置。
// 本地独立实现，不包含/链接其他应用源码；不接入原项目APC降噪处理。
// 本地独立实现：prepare不使能采集；有限超时读取，支持多个同步消费者。
#include "mic_capture.h"
#include "utils/logging.h"
#include "mi_ai.h"
#include "mi_sys.h"
#include "sv_sys.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <vector>
namespace bsp_308g {
namespace {
constexpr unsigned kPeriodSamples = 1024;
// V03每帧1024/16000=64ms；保留有限超时并覆盖一个完整周期。
constexpr int kReadTimeoutMs = 100;
constexpr unsigned kUserDepth = 8;
constexpr unsigned kKernelDepth = 16;
constexpr MI_S16 kInterfaceGain = 3;
constexpr int kDigitalGainDb = -3;
constexpr int kDpgaStepsPerDb = 8;
constexpr MI_S16 kDigitalGainSteps = kDigitalGainDb * kDpgaStepsPerDb;
constexpr auto kLevelLogInterval = std::chrono::seconds(2);
constexpr std::size_t kMaxConsumers = 4;
}
struct mic_capture::implementation {
    hal::audio_config config;
    std::shared_ptr<sv::sv_sys> environment;
    bool opened = false, attached = false, enabled = false;
    std::atomic<bool> exiting{true};
    std::atomic<int> error{hal::CONTROL_OK};
    std::mutex mutex;
    std::vector<pcm_consumer*> consumers;
    std::thread worker;
    // 只由采集线程访问；按完整S16_LE采样解码，不依赖缓冲对齐。
    void log_pcm_levels(const std::uint8_t* data, std::size_t bytes,
        std::uint32_t (&peak)[2], std::uint64_t (&nonzero)[2], std::uint64_t& frames,
        std::chrono::steady_clock::time_point& next_log)
    {
        const std::size_t frame_bytes = config.channels * 2;
        for (std::size_t offset = 0; offset < bytes; offset += frame_bytes) {
            for (std::uint32_t channel = 0; channel < config.channels; ++channel) {
                const auto* sample = data + offset + channel * 2;
                const unsigned raw = unsigned(sample[0]) | (unsigned(sample[1]) << 8);
                const std::uint32_t magnitude = raw < 0x8000u ? raw : 0x10000u - raw;
                peak[channel] = std::max(peak[channel], magnitude);
                if (magnitude) { ++nonzero[channel]; }
            }
        }
        frames += bytes / frame_bytes;
        const auto now = std::chrono::steady_clock::now();
        if (now >= next_log) {
            SV_LOG_INFO("audio.capture", "PCM levels: channels=%u frames=%llu peak=[%u,%u] nonzero=[%llu,%llu]",
                config.channels, static_cast<unsigned long long>(frames), peak[0], peak[1],
                static_cast<unsigned long long>(nonzero[0]), static_cast<unsigned long long>(nonzero[1]));
            peak[0] = peak[1] = 0; nonzero[0] = nonzero[1] = 0; frames = 0;
            next_log = now + kLevelLogInterval;
        }
        return;
    }
    void run()
    {
        unsigned failures = 0;
        std::uint32_t peak[2]{};
        std::uint64_t nonzero[2]{};
        std::uint64_t frames = 0;
        auto next_log = std::chrono::steady_clock::now() + kLevelLogInterval;
        while (!exiting.load()) {
            MI_AI_Data_t first{}, second{};
            const int read = MI_AI_Read(0, 0, &first, &second, kReadTimeoutMs);
            if (read != MI_SUCCESS) {
                if (!exiting.load() && ++failures == 20) {
                    error = hal::CONTROL_IO_ERROR;
                    SV_LOG_ERROR("audio.capture", "MI_AI_Read repeatedly failed: status=0x%x", read);
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                continue;
            }
            failures = 0; error = hal::CONTROL_OK;
            try {
                std::lock_guard<std::mutex> lock(mutex);
                const std::size_t bytes = first.u32Byte[0];
                if (!first.apvBuffer[0] || !bytes || bytes % (config.channels * 2)) {
                    error = hal::CONTROL_IO_ERROR;
                } else {
                    log_pcm_levels(static_cast<const std::uint8_t*>(first.apvBuffer[0]), bytes, peak, nonzero, frames, next_log);
                    for (auto* consumer : consumers) { consumer->receive_pcm_at(static_cast<const std::uint8_t*>(first.apvBuffer[0]), bytes, first.u64Pts); }
                }
            } catch (...) { error = hal::CONTROL_NO_MEMORY; }
            const int released = MI_AI_ReleaseData(0, 0, &first, &second);
            if (released != MI_SUCCESS) {
                error = hal::CONTROL_IO_ERROR;
                SV_LOG_ERROR("audio.capture", "MI_AI_ReleaseData failed: status=0x%x", released);
                break;
            }
        }
        return;
    }
};
mic_capture::mic_capture() : impl(std::make_unique<implementation>()) {}
mic_capture::~mic_capture() { deinitialize(); }
int mic_capture::configure(const hal::audio_config& config)
{
    if (!hal::valid_audio_config(config)) { return hal::CONTROL_UNSUPPORTED; }
    if (impl->opened) { return hal::same_audio_config(config, impl->config) ? 0 : hal::CONTROL_RESOURCE_BUSY; }
    impl->config = config; return 0;
}
int mic_capture::configuration(hal::audio_config& config) const { config = impl->config; return 0; }
int mic_capture::initialize()
{
    if (impl->opened && impl->attached) { return 0; }
    if (impl->opened) { return hal::CONTROL_INVALID_STATE; }
    impl->environment = sv::sv_sys::get_instance();
    if (!impl->environment) { return hal::CONTROL_CREATION_FAILED; }
    // V03实际内置MIC是DMIC，不初始化I2S时钟，也不绑定I2S接口。
    MI_AI_Attr_t attr{};
    attr.bInterleaved = TRUE;
    attr.enFormat = E_MI_AUDIO_FORMAT_PCM_S16_LE;
    attr.enSampleRate = static_cast<MI_AUDIO_SampleRate_e>(impl->config.sample_rate);
    attr.enSoundMode = impl->config.channels == 1 ? E_MI_AUDIO_SOUND_MODE_MONO : E_MI_AUDIO_SOUND_MODE_STEREO;
    attr.u32PeriodSize = kPeriodSamples;
    int status = MI_AI_Open(0, &attr);
    if (status != MI_SUCCESS) { SV_LOG_ERROR("audio.capture", "MI_AI_Open failed: status=0x%x", status); return hal::CONTROL_IO_ERROR; }
    impl->opened = true;
    MI_AI_If_e interfaces[] = {E_MI_AI_IF_DMIC_A_01};
    status = MI_AI_AttachIf(0, interfaces, 1);
    if (status == MI_SUCCESS) {
        impl->attached = true;
        MI_SYS_ChnPort_t port{};
        port.eModId = E_MI_MODULE_ID_AI;
        status = MI_SYS_SetChnOutputPortDepth(0, &port, kUserDepth, kKernelDepth);
    }
    if (status == MI_SUCCESS) {
        status = MI_AI_SetIfGain(interfaces[0], kInterfaceGain, kInterfaceGain);
    }
    if (status == MI_SUCCESS) {
        MI_S16 gains[] = {kDigitalGainSteps, kDigitalGainSteps};
        status = MI_AI_SetGain(0, 0, gains, static_cast<MI_U8>(impl->config.channels));
    }
    if (status != MI_SUCCESS) {
        SV_LOG_ERROR("audio.capture", "MIC preparation failed: status=0x%x", status);
        deinitialize(); return hal::CONTROL_IO_ERROR;
    }
    SV_LOG_INFO("audio.capture", "MIC prepared: DMIC_A_01 %uHz channels=%u S16_LE period=%u depth=%u/%u if_gain=%d/%d digital_gain_db=%d dpga_steps=%d read_timeout_ms=%d",
        impl->config.sample_rate, impl->config.channels, kPeriodSamples, kUserDepth, kKernelDepth,
        int(kInterfaceGain), int(kInterfaceGain), kDigitalGainDb, int(kDigitalGainSteps), kReadTimeoutMs);
    return 0;
}
int mic_capture::start()
{
    if (!impl->opened || !impl->attached) { return hal::CONTROL_INVALID_STATE; }
    if (impl->enabled) { return 0; }
    if (MI_AI_EnableChnGroup(0, 0) != MI_SUCCESS) { return hal::CONTROL_IO_ERROR; }
    impl->enabled = true; impl->error = 0; impl->exiting = false;
    try { impl->worker = std::thread(&implementation::run, impl.get()); }
    catch (...) { impl->exiting = true; stop(); return hal::CONTROL_NO_MEMORY; }
    SV_LOG_INFO("audio.capture", "MIC started"); return 0;
}
int mic_capture::stop()
{
    impl->exiting = true;
    if (impl->worker.joinable()) { impl->worker.join(); }
    if (!impl->enabled) { return 0; }
    if (MI_AI_DisableChnGroup(0, 0) != MI_SUCCESS) { return hal::CONTROL_IO_ERROR; }
    impl->enabled = false;
    SV_LOG_INFO("audio.capture", "MIC stopped"); return 0;
}
int mic_capture::deinitialize()
{
    const int stopped = stop();
    if (stopped) { return stopped; }
    if (impl->opened && MI_AI_Close(0) != MI_SUCCESS) { return hal::CONTROL_IO_ERROR; }
    impl->opened = impl->attached = false; impl->environment.reset(); return 0;
}
int mic_capture::attach(pcm_consumer* consumer)
{
    if (!consumer) { return hal::CONTROL_INVALID_ARGUMENT; }
    std::lock_guard<std::mutex> lock(impl->mutex);
    if (std::find(impl->consumers.begin(), impl->consumers.end(), consumer) != impl->consumers.end()) { return 0; }
    if (impl->consumers.size() >= kMaxConsumers) { return hal::CONTROL_RESOURCE_BUSY; }
    impl->consumers.push_back(consumer); return 0;
}
int mic_capture::detach(pcm_consumer* consumer)
{
    // 等本次同步交付返回后才移除，disconnect成功后不再使用消费者指针。
    std::lock_guard<std::mutex> lock(impl->mutex);
    auto& list = impl->consumers;
    list.erase(std::remove(list.begin(), list.end(), consumer), list.end()); return 0;
}
int mic_capture::status() const { return impl->error.load(); }
}

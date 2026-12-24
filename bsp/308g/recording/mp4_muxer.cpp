// 参考see0115 my_muxer_mp4/my_mp4_recorder的职责划分；本地独立实现。
// 仅链接公共FAAC/libmov，不包含或链接sv_stream_demo。
#include "mp4_muxer.h"
#include "mov-writer.h"
#include "mov-format.h"
#include "faac.h"
#include "utils/logging.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <vector>
#include <fcntl.h>
#include <unistd.h>
namespace bsp_308g {
namespace {
constexpr std::uint64_t kMaxFileBytes = 1536ULL * 1024 * 1024; // 32位SDK文件位置安全范围。
constexpr unsigned kAacSamples = 1024;
constexpr unsigned kAacBitrate = 64000;
constexpr unsigned kMaxAacFlushFrames = 16;
constexpr std::uint64_t kTimestampToleranceUs = 20000;
struct nal_view { const std::uint8_t* data; std::size_t size; };
// SDK每次交付一个完整Access Unit；拒绝缺少start code或异常长度。
std::vector<nal_view> split_annexb(const std::uint8_t* data, std::size_t bytes)
{
    std::vector<nal_view> result;
    std::size_t begin = 0;
    for (std::size_t i = 0; i + 3 <= bytes;) {
        std::size_t prefix = 0;
        if (i + 4 <= bytes && !data[i] && !data[i+1] && !data[i+2] && data[i+3] == 1) { prefix = 4; }
        else if (!data[i] && !data[i+1] && data[i+2] == 1) { prefix = 3; }
        if (!prefix) { ++i; continue; }
        if (begin) {
            auto end = i;
            while (end > begin && data[end-1] == 0) { --end; }
            if (end > begin) { result.push_back({data + begin, end - begin}); }
        } else if (i != 0) { return {}; }
        begin = i + prefix; i = begin;
    }
    if (begin && begin < bytes) { result.push_back({data + begin, bytes - begin}); }
    return result;
}
void append_length(std::vector<std::uint8_t>& out, std::size_t n, unsigned bytes)
{
    for (unsigned i = bytes; i; --i) { out.push_back(static_cast<std::uint8_t>(n >> (8 * (i - 1)))); }
    return;
}
}
struct mp4_muxer::implementation {
    hal::av_recorder_config config;
    FILE* file = nullptr;
    mov_writer_t* writer = nullptr;
    faacEncHandle aac = nullptr;
    std::vector<std::uint8_t> sps, pps, aac_output, audio_extra;
    std::vector<std::int16_t> pcm;
    std::deque<std::uint64_t> audio_timestamps;
    unsigned long input_samples = 0, max_output = 0;
    int video_track = -1, audio_track = -1;
    int io_error = 0;
    std::uint64_t origin = 0, last_video = 0, pcm_origin = 0, pcm_samples = 0;
    std::uint64_t videos = 0, audios = 0;
    bool skip_priming = true;
    bool opened = false, reserved = false;
    std::string temporary;
    static int read(void*, void*, std::uint64_t) { return -1; }
    static int write(void* opaque, const void* p, std::uint64_t n)
    {
        auto& self = *static_cast<implementation*>(opaque);
        const long position = std::ftell(self.file);
        if (position < 0 || n > kMaxFileBytes || static_cast<std::uint64_t>(position) + n > kMaxFileBytes ||
            std::fwrite(p, 1, n, self.file) != n) { self.io_error = hal::CONTROL_IO_ERROR; return -1; }
        return 0;
    }
    static int seek(void* opaque, std::int64_t offset)
    {
        auto& self = *static_cast<implementation*>(opaque);
        if (offset > static_cast<std::int64_t>(kMaxFileBytes) || offset < -static_cast<std::int64_t>(kMaxFileBytes) ||
            std::fseek(self.file, static_cast<long>(offset), offset < 0 ? SEEK_END : SEEK_SET)) {
            self.io_error = hal::CONTROL_IO_ERROR; return -1;
        }
        return 0;
    }
    static std::int64_t tell(void* opaque)
    {
        auto& self = *static_cast<implementation*>(opaque);
        const long result = std::ftell(self.file);
        if (result < 0) { self.io_error = hal::CONTROL_IO_ERROR; }
        return result;
    }
    int create_tracks()
    {
        if (sps.size() < 4 || pps.empty() || sps.size() > 65535 || pps.size() > 65535) { return hal::CONTROL_INVALID_STATE; }
        std::vector<std::uint8_t> avcc{1, sps[1], sps[2], sps[3], 0xff, 0xe1};
        append_length(avcc, sps.size(), 2); avcc.insert(avcc.end(), sps.begin(), sps.end());
        avcc.push_back(1); append_length(avcc, pps.size(), 2); avcc.insert(avcc.end(), pps.begin(), pps.end());
        video_track = mov_writer_add_video(writer, MOV_OBJECT_H264, config.video.width, config.video.height, avcc.data(), avcc.size());
        audio_track = mov_writer_add_audio(writer, MOV_OBJECT_AAC, config.audio.channels, 16,
            config.audio.sample_rate, audio_extra.data(), audio_extra.size());
        return video_track >= 0 && audio_track >= 0 && !io_error ? hal::CONTROL_OK : hal::CONTROL_IO_ERROR;
    }
    int encode(unsigned samples)
    {
        const int bytes = faacEncEncode(aac, samples ? reinterpret_cast<std::int32_t*>(pcm.data()) : nullptr,
            samples, aac_output.data(), aac_output.size());
        if (bytes < 0 || static_cast<std::size_t>(bytes) > aac_output.size()) { return -1; }
        if (!bytes) { return 0; }
        // 随附FAAC的解码起始延迟为1024 samples；丢弃首个编码块，保留输入PTS队列。
        if (skip_priming) { skip_priming = false; return bytes; }
        if (audio_timestamps.empty()) { return bytes; } // 只忽略flush产生的末尾填充。
        const auto pts = audio_timestamps.front(); audio_timestamps.pop_front();
        const auto relative = static_cast<std::int64_t>((pts - origin) / 1000);
        if (mov_writer_write(writer, audio_track, aac_output.data(), bytes, relative, relative, 0) || io_error) { return -1; }
        ++audios;
        return bytes;
    }
};
mp4_muxer::mp4_muxer() : impl(new implementation) {}
mp4_muxer::~mp4_muxer() { close(false); }
int mp4_muxer::open(const hal::av_recorder_config& config)
{
    auto& p = *impl;
    p.config = config; p.temporary = config.path + ".part";
    if (p.file || p.opened || config.video.codec != hal::video_codec::H264 || !hal::valid_audio_config(config.audio)) { return hal::CONTROL_INVALID_STATE; }
    // O_EXCL保证旧文件不会被覆盖；最终文件只在成功收尾后发布。
    const int reservation = ::open(config.path.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0644);
    if (reservation < 0) { return hal::CONTROL_IO_ERROR; }
    ::close(reservation); p.reserved = true;
    const int fd = ::open(p.temporary.c_str(), O_CREAT | O_EXCL | O_RDWR | O_CLOEXEC, 0644);
    if (fd < 0) { ::unlink(config.path.c_str()); p.reserved = false; return hal::CONTROL_IO_ERROR; }
    p.file = ::fdopen(fd, "w+b");
    if (!p.file) { ::close(fd); ::unlink(config.path.c_str()); p.reserved = false; return hal::CONTROL_IO_ERROR; }
    p.opened = true;
    static const mov_buffer_t io{implementation::read, implementation::write, implementation::seek, implementation::tell};
    p.writer = mov_writer_create(&io, &p, 0);
    p.aac = faacEncOpen(config.audio.sample_rate, config.audio.channels, &p.input_samples, &p.max_output);
    if (!p.writer || !p.aac || p.input_samples != kAacSamples * config.audio.channels || !p.max_output || p.max_output > 65536) { return hal::CONTROL_CREATION_FAILED; }
    auto* settings = faacEncGetCurrentConfiguration(p.aac);
    if (!settings) { return hal::CONTROL_CREATION_FAILED; }
    settings->mpegVersion = MPEG4; settings->aacObjectType = LOW; settings->inputFormat = FAAC_INPUT_16BIT;
    settings->outputFormat = 0; settings->useTns = 0; settings->bitRate = kAacBitrate / config.audio.channels;
    settings->quantqual = 0; settings->bandWidth = config.audio.sample_rate / 2;
    if (!faacEncSetConfiguration(p.aac, settings)) { return hal::CONTROL_CREATION_FAILED; }
    unsigned char* extra = nullptr; unsigned long length = 0;
    const int result = faacEncGetDecoderSpecificInfo(p.aac, &extra, &length);
    if (result < 0 || !extra || !length || length > 1024) { std::free(extra); return hal::CONTROL_CREATION_FAILED; }
    p.audio_extra.assign(extra, extra + length); std::free(extra);
    p.aac_output.resize(p.max_output); p.pcm.reserve(p.input_samples);
    return p.io_error;
}
int mp4_muxer::video(const std::uint8_t* data, std::size_t bytes, std::uint64_t pts)
{
    auto& p = *impl;
    const auto nals = split_annexb(data, bytes);
    if (nals.empty() || !pts) { return hal::CONTROL_IO_ERROR; }
    bool idr = false, vcl = false;
    std::vector<std::uint8_t> payload; payload.reserve(bytes + 64);
    for (const auto& nal : nals) {
        const unsigned type = nal.data[0] & 31;
        if (type == 7 || type == 8) {
            auto& parameter = type == 7 ? p.sps : p.pps;
            const std::vector<std::uint8_t> incoming(nal.data, nal.data + nal.size);
            if (p.origin && parameter != incoming) { return hal::CONTROL_IO_ERROR; }
            parameter = incoming;
        }
        idr = idr || type == 5; vcl = vcl || (type >= 1 && type <= 5);
        append_length(payload, nal.size, 4); payload.insert(payload.end(), nal.data, nal.data + nal.size);
    }
    if (!vcl) { return hal::CONTROL_OK; }
    if (!p.origin) {
        if (!idr || p.sps.empty() || p.pps.empty()) { return hal::CONTROL_OK; }
        const int tracks = p.create_tracks(); if (tracks) { return tracks; }
        p.origin = pts;
        SV_LOG_INFO("recording", "First H264 IDR: pts_us=%llu", static_cast<unsigned long long>(pts));
    }
    if (pts < p.origin || (p.videos && pts <= p.last_video)) { return hal::CONTROL_IO_ERROR; }
    const auto relative = static_cast<std::int64_t>((pts - p.origin) / 1000);
    if (mov_writer_write(p.writer, p.video_track, payload.data(), payload.size(), relative, relative,
        idr ? MOV_AV_FLAG_KEYFREAME : 0) || p.io_error) { return hal::CONTROL_IO_ERROR; }
    p.last_video = pts; ++p.videos;
    return hal::CONTROL_OK;
}
int mp4_muxer::audio(const std::uint8_t* data, std::size_t bytes, std::uint64_t pts)
{
    auto& p = *impl;
    const std::size_t frame_bytes = p.config.audio.channels * 2;
    if (!pts || !bytes || bytes % frame_bytes) { return hal::CONTROL_IO_ERROR; }
    if (!p.origin) { return hal::CONTROL_OK; }
    const auto rate = p.config.audio.sample_rate;
    const auto frames = bytes / frame_bytes;
    std::size_t skip = 0;
    if (pts < p.origin) {
        skip = std::min<std::uint64_t>(frames, ((p.origin - pts) * rate + 999999) / 1000000);
        data += skip * frame_bytes; bytes -= skip * frame_bytes; pts += skip * 1000000ULL / rate;
    }
    if (!bytes) { return hal::CONTROL_OK; }
    if (!p.pcm_origin) {
        p.pcm_origin = pts;
        SV_LOG_INFO("recording", "First recording PCM: pts_us=%llu offset_us=%llu rate=%u channels=%u",
            static_cast<unsigned long long>(pts), static_cast<unsigned long long>(pts - p.origin), rate, p.config.audio.channels);
    }
    const auto expected = p.pcm_origin + p.pcm_samples * 1000000ULL / rate;
    const auto difference = pts > expected ? pts - expected : expected - pts;
    if (difference > kTimestampToleranceUs) { return hal::CONTROL_IO_ERROR; }
    for (std::size_t offset = 0; offset < bytes; offset += 2) {
        if (p.pcm.empty()) { p.audio_timestamps.push_back(p.pcm_origin + p.pcm_samples * 1000000ULL / rate); }
        const std::uint16_t raw = std::uint16_t(data[offset]) | (std::uint16_t(data[offset+1]) << 8);
        p.pcm.push_back(static_cast<std::int16_t>(raw));
        if (p.pcm.size() % p.config.audio.channels == 0) { ++p.pcm_samples; }
        if (p.pcm.size() == p.input_samples) {
            if (p.encode(p.input_samples) < 0) { return hal::CONTROL_IO_ERROR; }
            p.pcm.clear();
        }
    }
    // 编码器应只缓存有限帧，异常时拒绝无限积累PTS。
    return p.audio_timestamps.size() <= kMaxAacFlushFrames ? hal::CONTROL_OK : hal::CONTROL_IO_ERROR;
}
int mp4_muxer::close(bool publish)
{
    auto& p = *impl;
    if (!p.reserved && !p.opened && !p.file && !p.aac && !p.writer) { return hal::CONTROL_OK; }
    int error = p.io_error;
    if (publish && p.origin && p.aac) {
        if (!p.pcm.empty()) {
            p.pcm.resize(p.input_samples, 0);
            if (p.encode(p.input_samples) < 0) { error = hal::CONTROL_IO_ERROR; }
            p.pcm.clear();
        }
        bool drained = false;
        for (unsigned i = 0; !error && i < kMaxAacFlushFrames; ++i) {
            const int result = p.encode(0);
            if (result < 0) { error = hal::CONTROL_IO_ERROR; break; }
            if (!result) { drained = true; break; }
        }
        if (!drained || !p.audio_timestamps.empty() || !p.videos || !p.audios) { error = hal::CONTROL_IO_ERROR; }
    }
    if (publish && (!p.videos || !p.audios)) { error = hal::CONTROL_IO_ERROR; }
    if (p.writer) { mov_writer_destroy(p.writer); p.writer = nullptr; }
    if (p.aac) { faacEncClose(p.aac); p.aac = nullptr; }
    if (p.io_error) { error = p.io_error; }
    if (p.file) {
        if (std::fflush(p.file) || std::ferror(p.file)) { error = hal::CONTROL_IO_ERROR; }
        if (::fsync(::fileno(p.file))) { error = hal::CONTROL_IO_ERROR; }
        if (std::fclose(p.file)) { error = hal::CONTROL_IO_ERROR; }
        p.file = nullptr;
    }
    if (publish && !error) {
        // 最终路径已由本对象O_EXCL占位；rename支持常见SD卡FAT文件系统。
        if (::rename(p.temporary.c_str(), p.config.path.c_str())) { error = hal::CONTROL_IO_ERROR; }
    }
    if ((!publish || error) && p.reserved) { ::unlink(p.config.path.c_str()); }
    p.reserved = false; p.opened = false;
    return error;
}
std::uint64_t mp4_muxer::video_frames() const { return impl->videos; }
std::uint64_t mp4_muxer::audio_frames() const { return impl->audios; }
bool mp4_muxer::ready() const { return impl->origin != 0; }
}

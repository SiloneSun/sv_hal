#ifndef HAL_AUDIO_H
#define HAL_AUDIO_H
#include "hal_base_node.h"
#include <cstddef>
namespace hal {
enum class audio_sample_format { pcm_s16_le };
// 当前首版通路固定16kHz；必须与USB描述符及平台采集一致，不提供隐式重采样。
constexpr std::uint32_t kUacSampleRate = 16000;
struct audio_config {
    std::uint32_t sample_rate = kUacSampleRate;
    std::uint32_t channels = 2;
    audio_sample_format format = audio_sample_format::pcm_s16_le;
};
inline bool valid_audio_config(const audio_config& c)
{ return c.sample_rate == kUacSampleRate && (c.channels == 1 || c.channels == 2) && c.format == audio_sample_format::pcm_s16_le; }
inline bool same_audio_config(const audio_config& a, const audio_config& b)
{ return a.sample_rate == b.sample_rate && a.channels == b.channels && a.format == b.format; }
struct audio_stream_status {
    int capture_status = CONTROL_OK;
    int transport_status = CONTROL_OK;
    std::uint64_t received_packets = 0;
    std::uint64_t sent_frames = 0;
    std::uint64_t dropped_packets = 0;
};
// PCM独立于视频宽高/像素格式，节点端口仍用于拓扑及feature归属。
class hal_audio_capture : public node {
public:
    virtual int set_config(const audio_config&) = 0; // init前；配置冲突不得改变现有采集。
    virtual int get_config(audio_config&) const = 0;
    virtual int capture_status() const = 0;
protected:
    hal_audio_capture() : node(0, 1) {}
};
class hal_uac_sink : public node {
public:
    virtual int set_config(const audio_config&) = 0;
    virtual audio_stream_status stream_status() const = 0;
protected:
    hal_uac_sink() : node(1, 0) {}
};
// 平台线程只通知App，不直接控制节点；handler须存活到release返回。
class uac_event_handler {
public:
    virtual ~uac_event_handler() = default;
    virtual int start_audio(const audio_config&) = 0;
    virtual int stop_audio() = 0;
};
class uac_device {
public:
    virtual ~uac_device() = default;
    virtual int prepare(uac_event_handler&, const audio_config&) = 0;
    virtual int preparation_status() const = 0;
    virtual void request_release() = 0;
    virtual int release() = 0;
};
}
#endif

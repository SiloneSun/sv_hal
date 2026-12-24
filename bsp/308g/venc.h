#ifndef BSP_308G_VENC_H
#define BSP_308G_VENC_H

#include "sv_venc.h"
#include "recording/encoded_consumer.h"

namespace bsp_308g {

struct venc_settings {
    sv::sv_subtype codec;
    unsigned width;
    unsigned height;
    unsigned fps;
    unsigned bitrate_bps; // bit/s；传入 SDK 码率字段时保持此单位。
    unsigned gop;
};

// 与 sv_venc 同一实例；开放原有启停返回值，不另建取流线程。
// stop 成功表示停止交付，不表示线程已 join 或硬件剩余码流已排空。
class venc_runtime {
public:
    virtual ~venc_runtime() = default;
    virtual bool start_capture() = 0;
    virtual bool stop_capture() = 0;
    virtual bool release_channel() = 0;
    virtual bool attach(encoded_consumer*) = 0;
    virtual bool detach(encoded_consumer*) = 0;
};

std::shared_ptr<sv::sv_venc> create_venc(const venc_settings& settings);

}
#endif

#include "utils/logging.h"
#include "venc.h"
#include "sv_venc_h264.h"
#include "sv_venc_h265.h"
#include "sv_venc_jpeg.h"
#include "sv_venc_dev.h"
#include <cstdint>
#include <mutex>

namespace bsp_308g {
namespace {

// 编码通道、启停、取流线程及缓冲管理均复用 sv_venc。
// 本地派生类仅开放有返回值的控制入口，并补充参数适配与校验。
template<class Encoder>
class controlled_venc final : public Encoder, public venc_runtime {
public:
    using Encoder::Encoder;
    venc_settings settings{};

    ~controlled_venc() override
    {
        if (!release_channel()) {
            SV_LOG_ERROR("bsp.venc", "308G VENC: destructor cleanup failed, dev=%d chn=%d",
                 this->m_devid, this->m_chnid);
        }
    }

    bool start_capture() override
    {
        if (m_capture_started) { return true; }
        if (!this->m_chn_created || this->m_fd != -1) { return false; }
        if (!Encoder::start()) {
            // StartRecvPic 失败时原实现尚未创建 selector，不能调用其 stop。
            // 保留 FD，交给 stop_capture 清理；CloseFd 失败仍允许重试。
            return false;
        }
        m_capture_started = true;
        // 原 start 不校验 GetFd；此时 selector 已建立，可安全走原 stop 清理。
        if (this->m_fd < 0) { return false; }
        if (settings.codec != sv::subtype_jpeg) { this->request_idr(); }
        return true;
    }

    bool stop_capture() override
    {
        if (m_capture_started) {
            // 原 stop 与 read_frame 共用 mutex，成功返回后不再向下游交付。
            // selector 线程保留在原对象内；这里不承诺 join 或硬件尾帧排空。
            if (!Encoder::stop()) { return false; }
            m_capture_started = false;
            return true;
        }
        if (this->m_fd >= 0) {
            // 仅处理原 start 的 StartRecvPic 失败路径，不重复正常启停流程。
            const auto status = MI_VENC_CloseFd(this->m_devid, this->m_chnid);
            if (status != MI_SUCCESS) {
                SV_LOG_ERROR("bsp.venc", "308G VENC: failed-start CloseFd failed, status=%d", status);
                return false;
            }
            this->m_fd = -1;
        }
        return true;
    }

    bool release_channel() override
    {
        if (!stop_capture()) { return false; }
        // 沿用 sv_venc 的销毁逻辑；其返回值不代表 SDK DestroyChn 已被检查。
        return this->destroy_chn();
    }

    bool attach(encoded_consumer* consumer) override
    {
        std::lock_guard<std::mutex> lock(m_consumer_mutex);
        if (!consumer || (m_consumer && m_consumer != consumer)) { return false; }
        m_consumer = consumer;
        return true;
    }
    bool detach(encoded_consumer* consumer) override
    {
        std::lock_guard<std::mutex> lock(m_consumer_mutex);
        if (m_consumer && m_consumer != consumer) { return false; }
        m_consumer = nullptr;
        return true;
    }
protected:
    void do_extend_process_before_send_out(mem_pool::buf_ptr& buffer) override
    {
        Encoder::do_extend_process_before_send_out(buffer);
        if (!buffer || buffer->get_len() <= 0) { return; }
        const auto* metadata = reinterpret_cast<const sv::ext64byte*>(buffer->get_ext64byte());
        std::lock_guard<std::mutex> lock(m_consumer_mutex);
        if (m_consumer && metadata) {
            m_consumer->receive_video(buffer->get_data(), buffer->get_len(), metadata->timestamp);
        }
        return;
    }
    bool start() override { return start_capture(); }
    bool stop() override { return stop_capture(); }

    bool fill_chn_info(MI_VENC_ChnAttr_t& attr) override
    {
        if (!Encoder::fill_chn_info(attr)) { return false; }
        // 基类参数单位是 1024 bit/s；这里覆盖 SDK 字段，保留 HAL 请求的精确 bit/s。
        if (settings.codec == sv::subtype_h264) {
            attr.stRcAttr.stAttrH264Cbr.u32BitRate = settings.bitrate_bps;
        } else if (settings.codec == sv::subtype_h265) {
            attr.stRcAttr.stAttrH265Cbr.u32BitRate = settings.bitrate_bps;
        } else {
            attr.stRcAttr.stAttrMjpegCbr.u32BitRate = settings.bitrate_bps;
        }
        return true;
    }

    bool can_connected(std::shared_ptr<sv::sv_port_out> up,
                       std::shared_ptr<sv::sv_port_in> down) override
    {
        const auto media = up ? up->get_mediainfo() : nullptr;
        if (!media || up->get_subtype() != sv::subtype_yuv420 ||
            media->v.rc.w != static_cast<int>(settings.width) ||
            media->v.rc.h != static_cast<int>(settings.height) ||
            up->get_fps() < static_cast<int>(settings.fps)) { return false; }
        if (!Encoder::can_connected(up, down)) {
            // 基类 CreateChn 后续步骤失败时可能未置 m_chn_created；保留已存在通道供 deinit。
            MI_VENC_ChnAttr_t attr{};
            if (MI_VENC_GetChnAttr(this->m_devid, this->m_chnid, &attr) == MI_SUCCESS) {
                this->m_chn_created = true;
            }
            return false;
        }
        return verify_channel();
    }

private:
    bool verify_channel()
    {
        MI_VENC_ChnAttr_t attr{};
        if (MI_VENC_GetChnAttr(this->m_devid, this->m_chnid, &attr) != MI_SUCCESS) { return false; }
        unsigned width = 0, height = 0, bitrate = 0, fps_num = 0, fps_den = 0, gop = 0;
        if (settings.codec == sv::subtype_h264) {
            if (attr.stRcAttr.eRcMode != E_MI_VENC_RC_MODE_H264CBR) { return false; }
            width = attr.stVeAttr.stAttrH264e.u32PicWidth;
            height = attr.stVeAttr.stAttrH264e.u32PicHeight;
            const auto& rc = attr.stRcAttr.stAttrH264Cbr;
            bitrate = rc.u32BitRate; fps_num = rc.u32SrcFrmRateNum;
            fps_den = rc.u32SrcFrmRateDen; gop = rc.u32Gop;
        } else if (settings.codec == sv::subtype_h265) {
            if (attr.stRcAttr.eRcMode != E_MI_VENC_RC_MODE_H265CBR) { return false; }
            width = attr.stVeAttr.stAttrH265e.u32PicWidth;
            height = attr.stVeAttr.stAttrH265e.u32PicHeight;
            const auto& rc = attr.stRcAttr.stAttrH265Cbr;
            bitrate = rc.u32BitRate; fps_num = rc.u32SrcFrmRateNum;
            fps_den = rc.u32SrcFrmRateDen; gop = rc.u32Gop;
        } else {
            if (attr.stRcAttr.eRcMode != E_MI_VENC_RC_MODE_MJPEGCBR) { return false; }
            width = attr.stVeAttr.stAttrJpeg.u32PicWidth;
            height = attr.stVeAttr.stAttrJpeg.u32PicHeight;
            const auto& rc = attr.stRcAttr.stAttrMjpegCbr;
            bitrate = rc.u32BitRate; fps_num = rc.u32SrcFrmRateNum; fps_den = rc.u32SrcFrmRateDen;
        }
        const bool matches = width == settings.width && height == settings.height &&
            bitrate == settings.bitrate_bps && fps_den &&
            std::uint64_t(fps_num) == std::uint64_t(settings.fps) * fps_den &&
            (settings.codec == sv::subtype_jpeg || gop == settings.gop);
        if (!matches) { SV_LOG_DEBUG("bsp.venc", "308G VENC: SDK channel configuration differs from requested values"); }
        return matches;
    }

    std::mutex m_consumer_mutex;
    encoded_consumer* m_consumer = nullptr;
    bool m_capture_started = false;
};

}

std::shared_ptr<sv::sv_venc> create_venc(const venc_settings& settings)
{
    auto dev = sv::sv_venc_dev::get_instance(static_cast<MI_VENC_ModType_e>(settings.codec));
    if (!dev) { return nullptr; }
    std::shared_ptr<sv::sv_venc> result;
    // 精确码率由 fill_chn_info 写入；基类仍保留一个安全的非零粗略值。
    const int kbps = settings.bitrate_bps / 1024 ? settings.bitrate_bps / 1024 : 1;
    if (settings.codec == sv::subtype_h264) {
        auto value = std::make_shared<controlled_venc<sv::sv_venc_h264>>(
            "hal308_venc", dev, dev->get_devid(), kbps, 2, settings.gop, 0, sv::sv_venc::normal);
        value->settings = settings; result = value;
    } else if (settings.codec == sv::subtype_h265) {
        auto value = std::make_shared<controlled_venc<sv::sv_venc_h265>>(
            "hal308_venc", dev, dev->get_devid(), kbps, 0, settings.gop, 0, sv::sv_venc::normal);
        value->settings = settings; result = value;
    } else if (settings.codec == sv::subtype_jpeg) {
        auto value = std::make_shared<controlled_venc<sv::sv_venc_jpeg>>(
            "hal308_venc", dev, dev->get_devid(), kbps);
        value->settings = settings; result = value;
    }
    if (!result || result->get_chnid() == sv::MAX_VENC_CHN_COUNT) { return nullptr; }
    return result;
}

}

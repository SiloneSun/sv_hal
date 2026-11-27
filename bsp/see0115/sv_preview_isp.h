#pragma once
#include "sv_isp.h"
#include <atomic>
#include <thread>
namespace see0115 {
// Own the asynchronous IQ task so stop can join it before HAL unbinds ports.
class sv_preview_isp final : public sv::sv_isp {
public:
    static std::shared_ptr<sv_preview_isp> create(const std::string& iq);
    ~sv_preview_isp() override;
    bool start() override;
    bool stop() override;
    void finish_iq();
    bool ready() const { return m_ready.load(); }
    bool failed() const { return m_failed.load(); }
private:
    sv_preview_isp(const std::shared_ptr<sv::sv_isp_dev>& dev, const std::string& iq);
    void load_iq();
    std::string m_iq;
    std::thread m_iq_thread;
    std::atomic<bool> m_cancel{false};
    std::atomic<bool> m_ready{false};
    std::atomic<bool> m_failed{false};
};
}

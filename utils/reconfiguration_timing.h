#ifndef SV_HAL_RECONFIGURATION_TIMING_H
#define SV_HAL_RECONFIGURATION_TIMING_H

#include "logging.h"
#include <chrono>

namespace sv_utils {
// 仅在控制路径使用；与 FB 恢复首帧日志使用同一单调时钟，单位为毫秒。
// 分阶段日志包含子阶段耗时，不能将父子阶段的 elapsed_ms 相加。
class reconfiguration_timing {
public:
    explicit reconfiguration_timing(const char* phase)
        : m_phase(phase), m_begin(std::chrono::steady_clock::now())
    {
        SV_LOG_DEBUG("reconfigure", "Reconfigure: phase=%s event=begin mono_ms=%lld", m_phase, milliseconds(m_begin));
    }
    ~reconfiguration_timing()
    {
        const auto now = std::chrono::steady_clock::now();
        SV_LOG_AT(m_completed && m_status == 0 ? sv_log::level::debug : sv_log::level::warn,
             "reconfigure", "Reconfigure: phase=%s event=end mono_ms=%lld elapsed_ms=%lld completed=%d status=%d",
             m_phase, milliseconds(now),
             static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(now - m_begin).count()),
             m_completed ? 1 : 0, m_status);
    }
    reconfiguration_timing(const reconfiguration_timing&) = delete;
    reconfiguration_timing& operator=(const reconfiguration_timing&) = delete;
    int finish(int status)
    {
        m_completed = true;
        m_status = status;
        return status;
    }
private:
    static long long milliseconds(std::chrono::steady_clock::time_point value)
    {
        return static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(value.time_since_epoch()).count());
    }
    const char* m_phase;
    std::chrono::steady_clock::time_point m_begin;
    // completed=0 表示异常退出或未走到正常返回，status 此时不代表成功。
    bool m_completed{false};
    int m_status{0};
};
}

#endif

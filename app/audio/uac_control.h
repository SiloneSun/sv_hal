#ifndef SX_APP_UAC_CONTROL_H
#define SX_APP_UAC_CONTROL_H
#include "hal/hal_audio.h"
#include <optional>
namespace sx_app {
enum class uac_operation { start, stop };
struct uac_command { uac_operation operation = uac_operation::stop; hal::audio_config config; };
struct uac_submission { int status = hal::CONTROL_UNSUPPORTED; std::uint64_t id = 0; };
struct uac_result { std::uint64_t id = 0; bool completed = false; int status = hal::CONTROL_WOULD_BLOCK; };
struct uac_snapshot {
    bool supported = false, accepting = false, prepared = false, running = false, cleanup_required = false;
    int preparation_status = hal::CONTROL_INVALID_STATE;
    int last_status = hal::CONTROL_OK;
    hal::audio_config config;
    hal::audio_stream_status stream;
};
// App借用此业务入口；仅入队/缓存查询可跨线程，tick及生命周期由main串行执行。
class uac_control {
public:
    virtual ~uac_control() = default;
    virtual uac_submission submit(const uac_command&) = 0;
    virtual std::optional<uac_result> query(std::uint64_t id) const = 0;
    virtual uac_snapshot snapshot() const = 0;
};
}
#endif

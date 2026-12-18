#ifndef SX_APP_HID_CHANNEL_H
#define SX_APP_HID_CHANNEL_H
#include "hid_protocol.h"
#include <atomic>
#include <memory>
#include <string>
namespace sx_app::snh {
enum class read_result { idle, report, failed, cancelled };
// OS传输边界；实现必须使用非阻塞I/O并定期检查stopping，不能阻塞相机主线程。
class hid_channel {
public:
    virtual ~hid_channel() = default;
    virtual bool open(const std::string& path) = 0;
    virtual read_result receive(wire_report& report, const std::atomic<bool>& stopping) = 0;
    virtual bool send(const std::vector<wire_report>& reports, const std::atomic<bool>& stopping) = 0;
    virtual void close() = 0;
};
std::unique_ptr<hid_channel> make_posix_hid_channel();
}
#endif

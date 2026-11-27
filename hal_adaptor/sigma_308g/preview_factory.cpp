#include "preview_factory.h"
#include "hal/hal_sensor.h"
#include "hal/hal_isp.h"
#include "hal/hal_scl.h"
#include "hal/hal_linux_fb.h"
#include "bsp/see0115/preview_session.h"
namespace hal_adaptor {
using see0115::preview_role;
// Endpoint exposes no frame address or platform binding mode to HAL/App.
class endpoint {
public:
    endpoint(std::shared_ptr<see0115::preview_session> session, preview_role role)
        : m_session(std::move(session)), m_role(role) {}
    virtual ~endpoint() = default;
protected:
    std::int8_t bind(hal::node& next, std::uint32_t out, std::uint32_t in, bool connect)
    {
        auto* peer = dynamic_cast<endpoint*>(&next);
        if (!peer || peer->m_session != m_session || out != 0 || in != 0) { return hal::CONTROL_UNSUPPORTED; }
        return connect ? m_session->connect(m_role, peer->m_role) : m_session->disconnect(m_role, peer->m_role);
    }
    std::shared_ptr<see0115::preview_session> m_session;
    preview_role m_role;
};
template<class Base, preview_role Role>
class adaptor : public Base, public endpoint {
public:
    explicit adaptor(const std::shared_ptr<see0115::preview_session>& session) : endpoint(session, Role) {}
    std::int8_t init() override { return m_session->init(Role); }
    std::int8_t deinit() override { return m_session->deinit(Role); }
    std::int8_t start() override { return m_session->start(Role); }
    std::int8_t stop() override { return m_session->stop(Role); }
protected:
    std::int8_t connect_next(hal::node& next, std::uint32_t out, std::uint32_t in) override { return bind(next, out, in, true); }
    std::int8_t disconnect_next(hal::node& next, std::uint32_t out, std::uint32_t in) override { return bind(next, out, in, false); }
};
class sensor final : public adaptor<hal::hal_sensor, preview_role::sensor> {
public:
    using adaptor::adaptor;
    // Exposure is ISP/3A controlled on this platform. Do not fake sensor support.
    std::int32_t set_exposure(std::uint32_t) override { return hal::CONTROL_UNSUPPORTED; }
    std::int32_t get_exposure(std::uint32_t&) override { return hal::CONTROL_UNSUPPORTED; }
};
class scl final : public adaptor<hal::hal_scl, preview_role::scl> {
public:
    using adaptor::adaptor;
    std::int32_t set_output_size(std::uint32_t w, std::uint32_t h) override { return m_session->set_output_size(w, h); }
};
class linux_fb final : public adaptor<hal::hal_linux_fb, preview_role::linux_fb> {
public:
    using adaptor::adaptor;
    std::int32_t set_device(const std::string& path) override { return m_session->set_device(path); }
};
preview_factory::preview_factory() : m_session(std::make_shared<see0115::preview_session>()) {}
std::shared_ptr<hal::node> preview_factory::create_hal_adaptor(hal::HW_TYPE type)
{
    unsigned slot;
    switch (type) {
    case hal::HW_TYPE_SENSOR: slot = 0; break;
    case hal::HW_TYPE_ISP: slot = 1; break;
    case hal::HW_TYPE_SCL: slot = 2; break;
    case hal::HW_TYPE_LINUX_FB: slot = 3; break;
    default: return nullptr;
    }
    // This initial board profile owns exactly one chain, not resource allocation.
    if (auto existing = m_nodes[slot].lock()) { return existing; }
    std::shared_ptr<hal::node> result;
    switch (type) {
    case hal::HW_TYPE_SENSOR: result = std::make_shared<sensor>(m_session); break;
    case hal::HW_TYPE_ISP: result = std::make_shared<adaptor<hal::hal_isp, preview_role::isp>>(m_session); break;
    case hal::HW_TYPE_SCL: result = std::make_shared<scl>(m_session); break;
    case hal::HW_TYPE_LINUX_FB: result = std::make_shared<linux_fb>(m_session); break;
    default: return nullptr;
    }
    m_nodes[slot] = result;
    return result;
}
}

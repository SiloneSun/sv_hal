#include "test_isp.h"

namespace hal_adaptor {

std::int8_t test_isp::init() { return m_bsp->init(); }
std::int8_t test_isp::deinit() { return m_bsp->deinit(); }
std::int8_t test_isp::start() { return m_bsp->start(); }
std::int8_t test_isp::stop() { return m_bsp->stop(); }

std::int8_t test_isp::connect_next(hal::node& next, std::uint32_t out, std::uint32_t in)
{
    auto* endpoint=dynamic_cast<test_endpoint*>(&next);
    if (!endpoint || out!=0 || in!=0) { return hal::CONTROL_UNSUPPORTED; }
    return m_bsp->connect_next(endpoint->bsp_node());
}

std::int8_t test_isp::disconnect_next(hal::node& next, std::uint32_t out, std::uint32_t in)
{
    auto* endpoint=dynamic_cast<test_endpoint*>(&next);
    if (!endpoint || out!=0 || in!=0) { return hal::CONTROL_UNSUPPORTED; }
    return m_bsp->disconnect_next(endpoint->bsp_node());
}

}

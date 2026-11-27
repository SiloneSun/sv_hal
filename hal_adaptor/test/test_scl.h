#ifndef HAL_ADAPTOR_TEST_SCL_H
#define HAL_ADAPTOR_TEST_SCL_H

#include "hal/hal_scl.h"
#include "test_endpoint.h"
#include "bsp/test/scl.h"

namespace hal_adaptor {

class test_scl final : public hal::hal_scl, public test_endpoint {
public:
    test_scl() : hal_scl(1, 1) {}
    std::int8_t init() override;
    std::int8_t deinit() override;
    std::int8_t start() override;
    std::int8_t stop() override;
    std::shared_ptr<test_bsp::node> bsp_node() const override { return m_bsp; }

protected:
    std::int32_t get_input_media_info(std::uint32_t index, hal::media_info& info) const override
    { return query_media_info(false,index,info); }
    std::int32_t get_output_media_info(std::uint32_t index, hal::media_info& info) const override
    { return query_media_info(true,index,info); }
    std::int8_t connect_next(hal::node& next, std::uint32_t out, std::uint32_t in) override;
    std::int8_t disconnect_next(hal::node& next, std::uint32_t out, std::uint32_t in) override;

private:
    std::shared_ptr<test_bsp::scl> m_bsp=std::make_shared<test_bsp::scl>();
};

}
#endif

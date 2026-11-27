#pragma once
#include "hal/hal_node_factory.h"
#include <array>
namespace see0115 { class preview_session; }
namespace hal_adaptor {
class preview_factory final : public hal::node_factory {
public:
    preview_factory();
    std::shared_ptr<hal::node> create_hal_adaptor(hal::HW_TYPE type) override;
private:
    std::shared_ptr<see0115::preview_session> m_session;
    std::array<std::weak_ptr<hal::node>, 4> m_nodes;
};
}

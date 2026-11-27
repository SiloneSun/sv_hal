#include "preview_factory.h"
namespace hal {
std::shared_ptr<node_factory> create_factory()
{
    return std::make_shared<hal_adaptor::preview_factory>();
}
}

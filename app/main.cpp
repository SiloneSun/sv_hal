#include "demo.h"
#include "hal/hal_node_factory.h"
#include <iostream>
#include "utils/log.h"

int main()
{
    // 平台由 CMake 选择，App 只调用 HAL 公共入口。
    auto factory = hal::create_factory();
    if (!factory) {
        std::cerr << "Failed to create platform factory.\n";
        return 1;
    }

    LOGD("test preview");
    // run_demo(*factory);
    auto ret = test_preview(*factory);
    return ret;
}

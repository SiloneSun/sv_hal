#ifndef HAL_ORIENTATION_TEST_H
#define HAL_ORIENTATION_TEST_H
#include "hal_display.h"
namespace hal {
// 可选平台测试能力，不改变正常显示查询接口；由控制主线程使用。
class orientation_test_control {
public:
    virtual ~orientation_test_control() = default;
    virtual int set_test_enabled(bool enabled) = 0;
    virtual int set_test_rotation(display_rotation rotation) = 0;
};
}
#endif

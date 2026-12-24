#ifndef SX_APP_SENSOR_MODE_SELECTION_H
#define SX_APP_SENSOR_MODE_SELECTION_H
#include "hal/hal_sensor_mode_selection.h"
namespace sx_app {
// 过渡期兼容既有录像/UVC及测试调用；纯规格选择逻辑已移到HAL，不反向依赖App。
using hal::select_adaptive_sensor_mode;
using hal::sensor_mode_covers;
using hal::select_sensor_mode;
}
#endif

#ifndef HAL_STATUS_H
#define HAL_STATUS_H

#include <cstdint>

namespace hal {

enum control_status : std::int32_t {
    CONTROL_OK = 0,
    CONTROL_UNSUPPORTED = -1,
    CONTROL_INVALID_ARGUMENT = -2,
    CONTROL_VERSION_MISMATCH = -3,
    CONTROL_INVALID_STATE = -4,
    CONTROL_WOULD_BLOCK = -5,
    CONTROL_RESOURCE_BUSY = -6, // 资源已被占用或与已有资源配置冲突。
    CONTROL_NO_MEMORY = -7,    // 对象或缓冲分配失败。
    CONTROL_CREATION_FAILED = -8, // 工厂未能生成有效节点。
    CONTROL_IO_ERROR = -9,
    CONTROL_TIMED_OUT = -10
};

}
#endif

#ifndef SV_HAL_LOG_HELPERS_H
#define SV_HAL_LOG_HELPERS_H

#include "logging.h"

// 本地辅助宏使用独立前缀，不定义或覆盖svbase/SDK的LOGD、LOGI等宏。
#define SV_CHECK_AND_RETURN(module, expr, msg) \
    do { \
        if ((expr) != 0) { \
            SV_LOG_ERROR(module, "%s", (msg)); \
            return 1; \
        } \
    } while (0)

#define SV_PTR_NULL_CHECK(module, ptr, msg) \
    do { \
        if ((ptr) == nullptr) { \
            SV_LOG_ERROR(module, "%s", (msg)); \
            return 1; \
        } \
    } while (0)

// 保留旧PRINT_ERRRET_INT的语义：表达式仅求值一次，非零时原样返回int32状态。
#define SV_RETURN_STATUS_IF_ERROR(module, expr) \
    do { \
        const std::int32_t sv_hal_check_status = (expr); \
        if (sv_hal_check_status != 0) { \
            SV_LOG_ERROR(module, "exec function:%s status=%d (0x%x)", #expr, \
                         sv_hal_check_status, static_cast<unsigned>(sv_hal_check_status)); \
            return sv_hal_check_status; \
        } \
    } while (0)

#endif

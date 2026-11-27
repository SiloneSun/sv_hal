#ifndef __MY_LOG_H__
#define __MY_LOG_H__

#include <stdio.h>

#define LOGD(...) \
    do { \
        printf(__VA_ARGS__); \
        printf("\n"); \
    } while (0)

#define CHECK_AND_RETURN(expr, msg) \
    do { if ((expr) != 0) { \
        LOGD("%s", (msg)); \
        return 1; \
    } } while (0)


#define PTR_NULL_CHECK(ptr, msg) \
    do { if ((ptr) == nullptr) { \
        LOGD("%s", (msg)); \
        return 1; \
    } } while (0)

#endif

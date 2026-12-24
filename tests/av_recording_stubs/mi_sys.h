#ifndef SV_TEST_MI_SYS_H
#define SV_TEST_MI_SYS_H
#include <cstdint>
using MI_U64 = std::uint64_t;
constexpr int MI_SUCCESS = 0;
int MI_SYS_GetCurPts(unsigned, MI_U64*);
#endif

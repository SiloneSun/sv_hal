#ifndef SV_HAL_LOGGING_H
#define SV_HAL_LOGGING_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace sv_log {

enum class level { trace, debug, info, warn, error, critical, off };
enum class result { ok, invalid_config, already_initialized, initialization_failed, output_error, not_initialized };

constexpr std::size_t kFileSizeBytes = 1024 * 1024;
constexpr std::size_t kTotalFiles = 3;
constexpr std::size_t kQueueCapacity = 1024;
// 完整输出记录（含前缀、截断标记及换行）的上限，不只是正文上限。
constexpr std::size_t kMaxRecordBytes = 4096;
constexpr std::size_t kErrorTextBytes = 256;

struct config {
    std::string directory{"/userdata/log"};
    level file_level{level::info};
    level console_level{level::off};
};

struct source_location {
    const char* module;
    const char* file;
    int line;
    const char* function;
};

struct statistics {
    bool initialized{false};
    std::uint64_t overwritten_records{0};
    std::uint64_t truncated_records{0};
    std::uint64_t errors{0};
    std::array<char, kErrorTextBytes> last_error{};
};

// 初始化可创建目录/打开文件，必须在业务线程启动前由控制线程调用。
// 已初始化时拒绝覆盖；失败可查询statistics后用新配置重试。
result initialize(const config& value = {}) noexcept;
// 队列不等待空位，满时覆盖最旧记录（包括旧错误日志），通过统计查询覆盖量。
// 仍有格式化、内存分配和短暂锁开销；不保证硬实时或零等待。
bool enabled(level severity) noexcept;
result set_levels(level file_level, level console_level) noexcept;
statistics get_statistics() noexcept;
// 先停止业务产生日志，再调用shutdown；它排空队列并等待后台IO完成。
// 返回output_error表示本次会话曾出错，不能据此假设日志完整。
// 未初始化/关闭后写入被忽略，重复shutdown返回ok；关闭后仍可查询上次统计。
// 刷新是fflush，不承诺断电保存；SIGKILL/崩溃不能保证排空。
result shutdown() noexcept;

// printf风格；格式字符串须可信，推荐使用下方宏。字符串在返回前完成复制。
// 不在信号处理函数调用。模块不提供底层sv_element/SDK日志拦截。
#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 3, 4)))
#endif
void write(level severity, source_location source, const char* format, ...) noexcept;

}

// 使用专用前缀，避免与svbase的LOGD/LOGI宏冲突。未启用时不计算日志参数。
#define SV_LOG_AT(severity, module, ...) \
    do { \
        if (::sv_log::enabled(severity)) { \
            ::sv_log::write(severity, {module, __FILE__, __LINE__, __func__}, __VA_ARGS__); \
        } \
    } while (0)
#define SV_LOG_TRACE(module, ...) SV_LOG_AT(::sv_log::level::trace, module, __VA_ARGS__)
#define SV_LOG_DEBUG(module, ...) SV_LOG_AT(::sv_log::level::debug, module, __VA_ARGS__)
#define SV_LOG_INFO(module, ...) SV_LOG_AT(::sv_log::level::info, module, __VA_ARGS__)
#define SV_LOG_WARN(module, ...) SV_LOG_AT(::sv_log::level::warn, module, __VA_ARGS__)
#define SV_LOG_ERROR(module, ...) SV_LOG_AT(::sv_log::level::error, module, __VA_ARGS__)
#define SV_LOG_CRITICAL(module, ...) SV_LOG_AT(::sv_log::level::critical, module, __VA_ARGS__)

#endif

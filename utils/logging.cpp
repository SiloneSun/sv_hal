#include "logging.h"

// spdlog及内置fmt只在此实现文件可见，不使用全局registry/default logger。
#include <spdlog/async_logger.h>
#include <spdlog/details/thread_pool.h>
#include <spdlog/pattern_formatter.h>
#include <spdlog/sinks/rotating_file_sink.h>
#include <spdlog/sinks/base_sink.h>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <exception>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <stdexcept>
#include <sys/stat.h>
#include <vector>
#include <utility>

namespace sv_log {
namespace {

constexpr std::size_t kWorkerThreads = 1;
constexpr std::size_t kModuleNameBytes = 64;
constexpr const char* kFileName = "sv_hal.log";
constexpr const char* kRecordPattern = "[%Y-%m-%d %H:%M:%S.%e] [%l] [tid=%t] [%s:%# %!] %v";
constexpr char kTruncationMarker[] = "...[truncated]";

struct counters {
    std::atomic<std::uint64_t> errors{0};
    std::atomic<std::uint64_t> truncated{0};
    std::mutex error_mutex;
    std::array<char, kErrorTextBytes> last_error{};

    void record_error(const char* message) noexcept
    {
        errors.fetch_add(1, std::memory_order_relaxed);
        try {
            std::lock_guard<std::mutex> lock(error_mutex);
            std::snprintf(last_error.data(), last_error.size(), "%s", message ? message : "unknown logging error");
        } catch (...) {
            // 不递归调用日志、不回退到串口，不向业务层抛出异常。
        }
        return;
    }
};

// 完整记录已在生产线程格式化并限制长度；各输出直接写副本，不追加第二个换行。
class record_formatter final : public spdlog::formatter {
public:
    void format(const spdlog::details::log_msg& message, spdlog::memory_buf_t& destination) override
    {
        destination.append(message.payload.begin(), message.payload.end());
        return;
    }
    std::unique_ptr<spdlog::formatter> clone() const override
    {
        return std::make_unique<record_formatter>();
    }
};

// spdlog 1.12.0的Linux stdout_sink未检查fwrite/fflush返回值；
// 本地实现检查返回值的输出端，避免把串口写失败误报为成功，不改动上游库。
class checked_stdout_sink final : public spdlog::sinks::base_sink<std::mutex> {
protected:
    void sink_it_(const spdlog::details::log_msg& message) override
    {
        spdlog::memory_buf_t formatted;
        formatter_->format(message, formatted);
        if (std::fwrite(formatted.data(), 1, formatted.size(), stdout) != formatted.size()) {
            throw std::runtime_error("console write failed");
        }
        return;
    }
    void flush_() override
    {
        if (std::fflush(stdout) != 0) { throw std::runtime_error("console flush failed"); }
        return;
    }
};

// 出错后停用该输出，避免每条消息都重试坏存储或产生同步错误打印。
// log/flush只由一个后台线程使用；shutdown在join以后才访问IO。
class guarded_sink final : public spdlog::sinks::sink {
public:
    enum class kind { file, console };
    guarded_sink(spdlog::sink_ptr output, std::shared_ptr<counters> counts, kind output_kind)
        : m_output(std::move(output)), m_counts(std::move(counts)), m_kind(output_kind) {}

    void log(const spdlog::details::log_msg& message) override
    {
        if (m_failed) { return; }
        try {
            m_output->log(message);
            // 只刷新真正接收了本条记录的输出；不因文件日志而刷新串口。
            m_output->flush();
        }
        catch (const std::exception& error) { fail(error.what()); }
        catch (...) { fail("unknown sink write error"); }
        return;
    }
    void flush() override
    {
        // 禁用串口时不能fflush(stdout)，否则会间接刷新其他模块的同步日志。
        if (m_failed || (m_kind == kind::console && level() == spdlog::level::off)) { return; }
        try { m_output->flush(); }
        catch (const std::exception& error) { fail(error.what()); }
        catch (...) { fail("unknown sink flush error"); }
        return;
    }
    void set_pattern(const std::string& pattern) override
    {
        m_output->set_pattern(pattern);
        return;
    }
    void set_formatter(std::unique_ptr<spdlog::formatter> formatter) override
    {
        m_output->set_formatter(std::move(formatter));
        return;
    }
private:
    void fail(const char* message) noexcept
    {
        m_failed = true;
        m_counts->record_error(message);
        return;
    }
    spdlog::sink_ptr m_output;
    std::shared_ptr<counters> m_counts;
    const kind m_kind;
    bool m_failed{false};
};

struct runtime {
    std::shared_ptr<counters> counts;
    std::shared_ptr<guarded_sink> file;
    std::shared_ptr<guarded_sink> console;
    std::shared_ptr<spdlog::async_logger> logger;
    // 最后声明，析构时最先停止并join，期间logger/sink/counters仍然有效。
    std::shared_ptr<spdlog::details::thread_pool> pool;
};

struct service {
    std::mutex lifecycle_mutex;
    std::shared_mutex state_mutex;
    statistics previous;
    std::unique_ptr<runtime> current;
};

service& instance()
{
    static service value;
    return value;
}

bool valid_level(level value)
{
    return value >= level::trace && value <= level::off;
}

spdlog::level::level_enum backend_level(level value)
{
    switch (value) {
    case level::trace: return spdlog::level::trace;
    case level::debug: return spdlog::level::debug;
    case level::info: return spdlog::level::info;
    case level::warn: return spdlog::level::warn;
    case level::error: return spdlog::level::err;
    case level::critical: return spdlog::level::critical;
    case level::off: return spdlog::level::off;
    }
    return spdlog::level::off;
}

bool accepts(const runtime& value, level severity)
{
    if (!valid_level(severity) || severity == level::off) { return false; }
    const auto converted = backend_level(severity);
    return value.file->should_log(converted) || value.console->should_log(converted);
}

statistics snapshot(const std::shared_ptr<counters>& counts)
{
    statistics value;
    value.errors = counts->errors.load(std::memory_order_relaxed);
    value.truncated_records = counts->truncated.load(std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(counts->error_mutex);
    value.last_error = counts->last_error;
    return value;
}

void check_existing_files(const std::string& directory)
{
    // 不删除用户旧文件。超限或不是普通文件时明确初始化失败，避免接受已违约存储。
    for (const auto* name : {"sv_hal.log", "sv_hal.1.log", "sv_hal.2.log"}) {
        struct stat info{};
        const auto path = directory + "/" + name;
        if (::stat(path.c_str(), &info) != 0) {
            if (errno == ENOENT) { continue; }
            throw std::runtime_error("cannot inspect log file: " + path);
        }
        if (!S_ISREG(info.st_mode) || info.st_size < 0 ||
            static_cast<std::uint64_t>(info.st_size) > kFileSizeBytes) {
            throw std::runtime_error("existing log must be a regular file <= 1MiB: " + path);
        }
    }
    return;
}

std::unique_ptr<runtime> create_runtime(const config& value, const std::shared_ptr<counters>& counts)
{
    check_existing_files(value.directory);
    auto created = std::make_unique<runtime>();
    created->counts = counts;
    created->file = std::make_shared<guarded_sink>(
        std::make_shared<spdlog::sinks::rotating_file_sink_mt>(value.directory + "/" + kFileName,
                                                            kFileSizeBytes, kTotalFiles - 1, false), counts, guarded_sink::kind::file);
    created->console = std::make_shared<guarded_sink>(std::make_shared<checked_stdout_sink>(), counts, guarded_sink::kind::console);
    created->file->set_level(backend_level(value.file_level));
    created->console->set_level(backend_level(value.console_level));
    created->file->set_formatter(std::make_unique<record_formatter>());
    created->console->set_formatter(std::make_unique<record_formatter>());
    created->pool = std::make_shared<spdlog::details::thread_pool>(kQueueCapacity, kWorkerThreads);
    const std::vector<spdlog::sink_ptr> outputs{created->file, created->console};
    created->logger = std::make_shared<spdlog::async_logger>("sv_hal", outputs.begin(), outputs.end(), created->pool,
                                                          spdlog::async_overflow_policy::overrun_oldest);
    created->logger->set_error_handler([counts](const std::string& message) { counts->record_error(message.c_str()); });
    created->logger->set_level(spdlog::level::trace);
    // guarded_sink在后台写每条记录后fflush，不发送额外flush队列项，
    // 也不对未达到串口级别的记录刷新stdout；覆盖计数只统计日志记录。
    // fflush不是fsync；正常关闭时再确认刷新。
    return created;
}

void make_record(runtime& value, level severity, source_location source, const char* format,
                 va_list arguments, spdlog::memory_buf_t& record)
{
    std::array<char, kMaxRecordBytes> body{};
    const int prefix = std::snprintf(body.data(), body.size(), "[%.*s] ", static_cast<int>(kModuleNameBytes),
                                     source.module ? source.module : "unknown");
    if (prefix < 0 || static_cast<std::size_t>(prefix) >= body.size()) {
        throw std::runtime_error("log module formatting failed");
    }
    const auto remaining = body.size() - static_cast<std::size_t>(prefix);
    const int length = std::vsnprintf(body.data() + prefix, remaining, format, arguments);
    if (length < 0) { throw std::runtime_error("log message formatting failed"); }
    const auto body_length = static_cast<std::size_t>(prefix) +
        std::min(static_cast<std::size_t>(length), remaining - 1);
    const spdlog::source_loc location{source.file ? source.file : "unknown", source.line,
                                      source.function ? source.function : "unknown"};
    const spdlog::details::log_msg message{location, "sv_hal", backend_level(severity),
                                          spdlog::string_view_t(body.data(), body_length)};
    // pattern_formatter含时间缓存，使用线程独立实例，无跨线程formatter锁。
    thread_local spdlog::pattern_formatter formatter(kRecordPattern);
    formatter.format(message, record);
    if (static_cast<std::size_t>(length) >= remaining || record.size() > kMaxRecordBytes) {
        constexpr auto marker_length = sizeof(kTruncationMarker) - 1;
        record.resize(std::min(record.size(), kMaxRecordBytes - marker_length - 1));
        record.append(kTruncationMarker, kTruncationMarker + marker_length);
        record.push_back('\n');
        value.counts->truncated.fetch_add(1, std::memory_order_relaxed);
    }
    return;
}

void write_arguments(level severity, source_location source, const char* format, va_list arguments) noexcept
{
    try {
        auto& owner = instance();
        std::shared_lock<std::shared_mutex> lock(owner.state_mutex);
        if (!owner.current || !accepts(*owner.current, severity)) { return; }
        try {
            if (!format) { throw std::runtime_error("null log format"); }
            spdlog::memory_buf_t record;
            make_record(*owner.current, severity, source, format, arguments, record);
            // source_loc不传入异步队列，避免保存调用方临时字符串的裸指针。
            owner.current->logger->log(backend_level(severity), spdlog::string_view_t(record.data(), record.size()));
        } catch (const std::exception& error) { owner.current->counts->record_error(error.what()); }
        catch (...) { owner.current->counts->record_error("unknown logging error"); }
    } catch (...) {
        // 锁/服务访问失败不允许影响相机流程，也不做同步输出。
    }
    return;
}

}

result initialize(const config& value) noexcept
{
    try {
        auto& owner = instance();
        std::lock_guard<std::mutex> lifecycle(owner.lifecycle_mutex);
        {
            std::shared_lock<std::shared_mutex> lock(owner.state_mutex);
            if (owner.current) { return result::already_initialized; }
        }
        if (value.directory.empty() || value.directory.find('\0') != std::string::npos ||
            !valid_level(value.file_level) || !valid_level(value.console_level)) {
            return result::invalid_config;
        }
        auto counts = std::make_shared<counters>();
        std::unique_ptr<runtime> created;
        try { created = create_runtime(value, counts); }
        catch (const std::exception& error) { counts->record_error(error.what()); }
        catch (...) { counts->record_error("unknown logging initialization error"); }
        std::unique_lock<std::shared_mutex> lock(owner.state_mutex);
        if (!created) {
            owner.previous = snapshot(counts);
            return result::initialization_failed;
        }
        owner.current = std::move(created);
        return result::ok;
    } catch (...) { return result::initialization_failed; }
}

bool enabled(level severity) noexcept
{
    try {
        auto& owner = instance();
        std::shared_lock<std::shared_mutex> lock(owner.state_mutex);
        return owner.current && accepts(*owner.current, severity);
    } catch (...) { return false; }
}

result set_levels(level file_level, level console_level) noexcept
{
    if (!valid_level(file_level) || !valid_level(console_level)) { return result::invalid_config; }
    try {
        auto& owner = instance();
        std::shared_lock<std::shared_mutex> lock(owner.state_mutex);
        if (!owner.current) { return result::not_initialized; }
        owner.current->file->set_level(backend_level(file_level));
        owner.current->console->set_level(backend_level(console_level));
        return result::ok;
    } catch (...) { return result::output_error; }
}

statistics get_statistics() noexcept
{
    try {
        auto& owner = instance();
        std::shared_lock<std::shared_mutex> lock(owner.state_mutex);
        if (!owner.current) { return owner.previous; }
        auto value = snapshot(owner.current->counts);
        value.initialized = true;
        value.overwritten_records = owner.current->pool->overrun_counter();
        return value;
    } catch (...) {
        statistics value;
        value.errors = 1;
        return value;
    }
}

result shutdown() noexcept
{
    try {
        auto& owner = instance();
        std::lock_guard<std::mutex> lifecycle(owner.lifecycle_mutex);
        std::unique_ptr<runtime> closing;
        {
            std::unique_lock<std::shared_mutex> lock(owner.state_mutex);
            if (!owner.current) { return result::ok; }
            closing = std::move(owner.current);
        }
        // 脱离服务后新写入立即忽略，不持状态锁等待慢存储。
        // 生产入口已退出，计数不会再增加；pool析构以block方式追加终止项并join。
        const auto overwritten = closing->pool->overrun_counter();
        closing->pool.reset();
        closing->file->flush();
        closing->console->flush();
        auto value = snapshot(closing->counts);
        value.overwritten_records = overwritten;
        closing.reset();
        {
            std::unique_lock<std::shared_mutex> lock(owner.state_mutex);
            owner.previous = value;
        }
        return value.errors == 0 ? result::ok : result::output_error;
    } catch (...) { return result::output_error; }
}

void write(level severity, source_location source, const char* format, ...) noexcept
{
    va_list arguments;
    va_start(arguments, format);
    write_arguments(severity, source, format, arguments);
    va_end(arguments);
    return;
}

}

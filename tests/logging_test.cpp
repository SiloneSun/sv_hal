#include "utils/logging.h"
#include "utils/log.h"
#include "utils/reconfiguration_timing.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <cerrno>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>
#include <fcntl.h>
#include <unistd.h>

namespace {
namespace fs = std::filesystem;

void check(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << message << '\n';
        std::abort();
    }
    return;
}

class temporary_directory {
public:
    temporary_directory()
    {
        char pattern[] = "/tmp/sv_hal_logging_test_XXXXXX";
        const char* created = ::mkdtemp(pattern);
        check(created != nullptr, "create test directory");
        path = created;
    }
    ~temporary_directory()
    {
        sv_log::shutdown();
        std::error_code error;
        fs::remove_all(path, error);
    }
    sv_log::config configuration() const
    {
        sv_log::config value;
        value.directory = path.string();
        return value;
    }
    fs::path path;
};

std::string contents(const fs::path& path)
{
    std::ifstream input(path, std::ios::binary);
    check(input.good(), "read log file");
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

// 捕获错误：停机不排空队列、格式参数未复制或过滤失效。
void test_levels_drain_and_append()
{
    temporary_directory directory;
    const auto config = directory.configuration();
    check(sv_log::initialize(config) == sv_log::result::ok, "initialize logger");
    check(sv_log::initialize(config) == sv_log::result::already_initialized, "reject duplicate init");
    int evaluated = 0;
    SV_LOG_DEBUG("test", "invisible=%d", ++evaluated);
    check(evaluated == 0, "disabled macro must not evaluate arguments");
    for (int i = 0; i < 100; ++i) { SV_LOG_INFO("test", "first-session-%d", i); }
    check(sv_log::shutdown() == sv_log::result::ok, "drain logger");
    auto text = contents(directory.path / "sv_hal.log");
    check(text.find("first-session-99") != std::string::npos, "last queued record persisted");
    check(text.find("[test]") != std::string::npos && text.find("logging_test.cpp:") != std::string::npos,
          "module and source metadata persisted");
    check(text.find("invisible") == std::string::npos, "debug filtered");
    check(sv_log::initialize(config) == sv_log::result::ok, "restart logger");
    check(sv_log::set_levels(sv_log::level::debug, sv_log::level::off) == sv_log::result::ok, "set levels");
    SV_LOG_DEBUG("test", "second-session");
    check(sv_log::shutdown() == sv_log::result::ok, "drain second session");
    text = contents(directory.path / "sv_hal.log");
    check(text.find("first-session-99") != std::string::npos &&
          text.find("second-session") != std::string::npos, "append after restart");
}

// 捕获错误：并发写入覆盖共享格式化缓冲、shutdown遗漏其他线程的尾部日志。
void test_parallel_writers()
{
    temporary_directory directory;
    check(sv_log::initialize(directory.configuration()) == sv_log::result::ok, "initialize concurrent writers");
    std::vector<std::thread> writers;
    for (int worker = 0; worker < 4; ++worker) {
        writers.emplace_back([worker] {
            for (int record = 0; record < 100; ++record) {
                SV_LOG_INFO("test", "worker=%d record=%d", worker, record);
            }
        });
    }
    for (auto& writer : writers) { writer.join(); }
    check(sv_log::shutdown() == sv_log::result::ok, "drain concurrent writers");
    const auto text = contents(directory.path / "sv_hal.log");
    check(std::count(text.begin(), text.end(), '\n') == 400, "all concurrent records persisted");
    for (int worker = 0; worker < 4; ++worker) {
        check(text.find("worker=" + std::to_string(worker) + " record=99") != std::string::npos,
              "each producer tail persisted");
    }
}

// 捕获错误：shutdown和在途入队竞争导致悬空线程池，或关闭后仍接收日志。
void test_shutdown_with_active_producers()
{
    temporary_directory directory;
    check(sv_log::initialize(directory.configuration()) == sv_log::result::ok, "initialize shutdown race");
    std::atomic<int> ready{0};
    std::atomic<bool> stopped{false};
    std::vector<std::thread> writers;
    for (int worker = 0; worker < 2; ++worker) {
        writers.emplace_back([worker, &ready, &stopped] {
            SV_LOG_INFO("test", "race-start-%d", worker);
            ready.fetch_add(1);
            for (int record = 0; record < 10000 && !stopped.load(); ++record) {
                SV_LOG_INFO("test", "race-worker=%d record=%d", worker, record);
            }
        });
    }
    while (ready.load() != 2) { std::this_thread::yield(); }
    const auto status = sv_log::shutdown();
    stopped.store(true);
    for (auto& writer : writers) { writer.join(); }
    int evaluated = 0;
    SV_LOG_ERROR("test", "ignored-after-close-%d", ++evaluated);
    sv_log::write(sv_log::level::error, {"test", __FILE__, __LINE__, __func__}, "direct-after-close");
    check(status == sv_log::result::ok && evaluated == 0, "shutdown race completes and disables macros");
    for (const auto& entry : fs::directory_iterator(directory.path)) {
        const auto text = contents(entry.path());
        check(text.find("ignored-after-close") == std::string::npos &&
              text.find("direct-after-close") == std::string::npos, "closed logger rejects all writes");
    }
}

// 捕获错误：迁移错误辅助宏时重复执行表达式，或改变原返回状态。
int checked_status(int& evaluations, int status)
{
    SV_RETURN_STATUS_IF_ERROR("test", (++evaluations, status));
    return 0;
}

void test_error_helpers_and_timing_filter()
{
    temporary_directory directory;
    check(sv_log::initialize(directory.configuration()) == sv_log::result::ok, "initialize migration helpers");
    int evaluations = 0;
    check(checked_status(evaluations, -7) == -7 && evaluations == 1, "preserve error status and evaluate once");
    check(checked_status(evaluations, 0) == 0 && evaluations == 2, "success continues");
    {
        sv_utils::reconfiguration_timing timer("hidden-timing");
        timer.finish(0);
    }
    check(sv_log::set_levels(sv_log::level::debug, sv_log::level::off) == sv_log::result::ok, "enable detailed timing");
    {
        sv_utils::reconfiguration_timing timer("visible-timing");
        timer.finish(0);
    }
    check(sv_log::shutdown() == sv_log::result::ok, "drain migration helpers");
    const auto text = contents(directory.path / "sv_hal.log");
    check(text.find("status=-7") != std::string::npos, "helper error enters new logger");
    check(text.find("hidden-timing") == std::string::npos && text.find("visible-timing") != std::string::npos,
          "detailed timing follows log level");
}

// 捕获错误：正文未限制、完整记录超过4KiB、截断未标记。
void test_long_record_is_bounded()
{
    temporary_directory directory;
    check(sv_log::initialize(directory.configuration()) == sv_log::result::ok, "initialize long record test");
    std::string message(20000, 'X');
    SV_LOG_INFO("test", "%s", message.c_str());
    check(sv_log::shutdown() == sv_log::result::ok, "drain long record");
    const auto text = contents(directory.path / "sv_hal.log");
    check(text.size() <= 4096 && !text.empty() && text.back() == '\n', "complete record <= 4096 bytes");
    check(text.find("[truncated]") != std::string::npos, "truncation visible");
    check(sv_log::get_statistics().truncated_records == 1, "one truncated record counted once");
}

// 捕获错误：max_files把三个历史文件当总数，或重新启动丢失历史文件。
void test_three_files_and_restart_rotation()
{
    temporary_directory directory;
    for (const auto* name : {"sv_hal.log", "sv_hal.1.log", "sv_hal.2.log"}) {
        std::ofstream output(directory.path / name, std::ios::binary);
        output << std::string(1048576, 'A');
    }
    check(sv_log::initialize(directory.configuration()) == sv_log::result::ok, "initialize rotation");
    SV_LOG_INFO("test", "new-after-full-file");
    check(sv_log::shutdown() == sv_log::result::ok, "drain rotation");
    check(contents(directory.path / "sv_hal.log").find("new-after-full-file") != std::string::npos,
          "new record written after rotating full file");
    std::size_t count = 0;
    for (const auto& entry : fs::directory_iterator(directory.path)) {
        check(entry.file_size() <= 1048576, "every log file <= 1MiB");
        ++count;
    }
    check(count == 3, "only current plus two historical files");
}

// 捕获错误：初始化失败抛到业务层、静默回退串口或留下半初始化对象。
void test_initialization_error_and_retry()
{
    temporary_directory directory;
    auto config = directory.configuration();
    config.directory = "/dev/null/child";
    check(sv_log::initialize(config) == sv_log::result::initialization_failed, "report invalid storage");
    const auto stats = sv_log::get_statistics();
    check(!stats.initialized && stats.errors > 0 && stats.last_error[0] != '\0', "retain storage error");
    check(sv_log::initialize(directory.configuration()) == sv_log::result::ok, "retry valid storage");
    SV_LOG_INFO("test", "after-init-error");
    check(sv_log::shutdown() == sv_log::result::ok, "shutdown after init error");
    check(contents(directory.path / "sv_hal.log").find("after-init-error") != std::string::npos,
          "retry writes successfully");
}

// 捕获错误：写入失败触发同步串口输出、未反馈后台错误、无法停止。
void test_runtime_storage_error()
{
    temporary_directory directory;
    auto config = directory.configuration();
    config.directory = (directory.path / "logs").string();
    check(sv_log::initialize(config) == sv_log::result::ok, "initialize runtime error test");
    // 目录改名后原fd仍可写；原路径被普通文件占用，轮换重开必然失败。
    fs::rename(directory.path / "logs", directory.path / "retired");
    std::ofstream(directory.path / "logs") << "not a directory";
    const std::string message(4000, 'E');
    for (int i = 0; i < 400; ++i) { SV_LOG_INFO("test", "%s", message.c_str()); }
    check(sv_log::shutdown() == sv_log::result::output_error, "report async file failure");
    const auto stats = sv_log::get_statistics();
    check(!stats.initialized && stats.errors > 0 && stats.last_error[0] != '\0', "retain async failure");
}

// 捕获错误：采用忽略fwrite/fflush错误的console sink，错误输出仍返回成功。
void test_console_write_error()
{
    temporary_directory directory;
    const int original_stdout = ::dup(STDOUT_FILENO);
    const int full = ::open("/dev/full", O_WRONLY);
    check(original_stdout >= 0 && full >= 0, "prepare failed console");
    std::fflush(stdout);
    check(::dup2(full, STDOUT_FILENO) >= 0, "redirect console to full device");
    ::close(full);
    auto config = directory.configuration();
    config.console_level = sv_log::level::info;
    check(sv_log::initialize(config) == sv_log::result::ok, "initialize failed console");
    SV_LOG_INFO("test", "file-still-works");
    const auto stopped = sv_log::shutdown();
    const auto stats = sv_log::get_statistics();
    check(::dup2(original_stdout, STDOUT_FILENO) >= 0, "restore console after error");
    ::close(original_stdout);
    std::clearerr(stdout);
    check(stopped == sv_log::result::output_error && stats.errors > 0, "console error reported");
    check(contents(directory.path / "sv_hal.log").find("file-still-works") != std::string::npos,
          "console failure does not disable file sink");
}

// 捕获错误：慢输出使生产线程等待队列空间，或覆盖量没有统计。
void test_full_queue_does_not_wait_for_output()
{
    temporary_directory directory;
    int descriptors[2];
    check(::pipe(descriptors) == 0, "create controlled slow console");
    const int original_stdout = ::dup(STDOUT_FILENO);
    check(original_stdout >= 0, "save stdout");
    std::fflush(stdout);
    const int flags = ::fcntl(descriptors[1], F_GETFL);
    check(flags >= 0 && ::fcntl(descriptors[1], F_SETFL, flags | O_NONBLOCK) == 0, "fill pipe without blocking");
    const std::string filler(4096, 'P');
    while (::write(descriptors[1], filler.data(), filler.size()) > 0) {}
    check(errno == EAGAIN || errno == EWOULDBLOCK, "pipe actually full");
    check(::fcntl(descriptors[1], F_SETFL, flags) == 0, "restore blocking console fd");
    check(::dup2(descriptors[1], STDOUT_FILENO) >= 0, "redirect stdout to full pipe");
    ::close(descriptors[1]);
    auto config = directory.configuration();
    config.console_level = sv_log::level::info;
    check(sv_log::initialize(config) == sv_log::result::ok, "initialize slow console");
    std::atomic<bool> finished{false};
    std::thread producer([&finished] {
        for (int i = 0; i < 2200; ++i) { SV_LOG_INFO("test", "queue-pressure-%d", i); }
        finished.store(true);
    });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (!finished.load() && std::chrono::steady_clock::now() < deadline) { std::this_thread::yield(); }
    const bool completed_without_drain = finished.load();
    const auto overwritten = sv_log::get_statistics().overwritten_records;
    // 无论断言结果如何先解除IO阻塞，确保错误实现也能退出测试。
    std::thread reader([read_fd = descriptors[0]] {
        char buffer[4096];
        while (::read(read_fd, buffer, sizeof(buffer)) > 0) {}
        ::close(read_fd);
    });
    producer.join();
    sv_log::shutdown();
    std::fflush(stdout);
    check(::dup2(original_stdout, STDOUT_FILENO) >= 0, "restore stdout");
    ::close(original_stdout);
    reader.join();
    check(completed_without_drain, "producer must complete while output is blocked");
    check(overwritten > 0, "overwritten records counted");
}
}

int main()
{
    test_levels_drain_and_append();
    test_parallel_writers();
    test_shutdown_with_active_producers();
    test_error_helpers_and_timing_filter();
    test_long_record_is_bounded();
    test_three_files_and_restart_rotation();
    test_initialization_error_and_retry();
    test_runtime_storage_error();
    test_console_write_error();
    test_full_queue_does_not_wait_for_output();
    return 0;
}

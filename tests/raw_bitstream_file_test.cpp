#include "bsp/308g/raw_bitstream_file.h"
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <sys/resource.h>
#include <sys/wait.h>
#include <signal.h>
#include <unistd.h>

namespace {
void check(bool condition)
{
    if (!condition) { std::abort(); }
    return;
}
std::string read_file(const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}
}

int main()
{
    char directory[] = "/tmp/hal_bitstream_test_XXXXXX";
    check(::mkdtemp(directory) != nullptr);
    const std::string path = std::string(directory) + "/record.h264";
    const std::string next = std::string(directory) + "/record.h265";
    {
        bsp_308g::raw_bitstream_file file;
        check(!file.start());
        check(!file.set_path("") && !file.set_path(std::string("a\0b", 3)));
        check(file.set_path(path));
        check(file.created_path().empty());
        check(::access(path.c_str(), F_OK) != 0); // set_path 不创建文件。
        check(file.start());
        check(file.created_path() == path);
        check(!file.set_path(next) && !file.start());
        const std::string bytes("\0\0\0\1\x67\0\xff", 7);
        check(file.append(bytes.data(), bytes.size()));
        check(file.stop() && file.stop());
        check(read_file(path) == bytes && file.created_path() == path);
        check(!file.start()); // 已有文件不可覆盖。
        check(read_file(path) == bytes);
        // 独立写入者竞争同名路径，排他创建失败绝不能报告文件由本节点创建。
        bsp_308g::raw_bitstream_file competitor;
        check(competitor.set_path(path) && !competitor.start() && competitor.created_path().empty());
        check(file.set_path(next) && file.created_path().empty() && file.start());
        check(file.append(bytes.data(), bytes.size()) && file.stop());
        check(read_file(next) == bytes);
        check(file.set_path(std::string(directory) + "/missing/file") && !file.start());
    }
    // 用独立子进程限制文件大小，制造真实 write 失败；不改变测试父进程限制。
    const auto child = ::fork();
    check(child >= 0);
    if (child == 0) {
        check(::signal(SIGXFSZ, SIG_IGN) != SIG_ERR);
        rlimit limit{1, 1};
        check(::setrlimit(RLIMIT_FSIZE, &limit) == 0);
        bsp_308g::raw_bitstream_file file;
        const auto failed = std::string(directory) + "/failed.mjpg";
        check(file.set_path(failed) && file.start());
        check(!file.append("1234", 4)); // 可能先短写，再报告 EFBIG。
        check(!file.append("5", 1));
        check(!file.stop()); // 首次 stop 报告录像不完整。
        check(!file.start() && !file.set_path(path));
        check(file.stop()); // 重试仅确认资源清理，不代表原录像完整。
        check(file.set_path(path) && !file.start());
        ::_exit(0);
    }
    int status = 0;
    check(::waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    check(::unlink(path.c_str()) == 0 && ::unlink(next.c_str()) == 0);
    check(::unlink((std::string(directory) + "/failed.mjpg").c_str()) == 0);
    check(::rmdir(directory) == 0);
    return 0;
}

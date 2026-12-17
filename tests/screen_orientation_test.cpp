#include "bsp/308g/screen_orientation.h"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <unistd.h>
#include <thread>

namespace {

void require(bool condition)
{
    if (!condition) { std::abort(); }
    return;
}

void check_state(const std::string& path, const char* text,
                 bsp_308g::orientation_query_result expected,
                 bsp_308g::screen_orientation expected_orientation)
{
    {
        std::ofstream file(path, std::ios::trunc);
        file << text;
        require(file.good());
    }
    auto orientation = bsp_308g::screen_orientation::portrait;
    require(bsp_308g::query_screen_orientation(orientation, path.c_str()) == expected);
    require(orientation == expected_orientation);
    return;
}

}

int main()
{
    char directory[] = "/tmp/hal_screen_orientation_XXXXXX";
    require(::mkdtemp(directory) != nullptr);
    const std::string path = std::string(directory) + "/state";
    using bsp_308g::orientation_query_result;
    using bsp_308g::screen_orientation;

    auto orientation = screen_orientation::portrait;
    require(bsp_308g::query_screen_orientation(orientation, path.c_str()) ==
            orientation_query_result::unsupported);
    require(orientation == screen_orientation::portrait);
    check_state(path, "0\n", orientation_query_result::ok, screen_orientation::portrait);
    check_state(path, "1\n", orientation_query_result::ok, screen_orientation::landscape);
    check_state(path, " \t0\r\n", orientation_query_result::ok, screen_orientation::portrait);
    check_state(path, "", orientation_query_result::failed, screen_orientation::portrait);
    check_state(path, "-22\n", orientation_query_result::failed, screen_orientation::portrait);
    check_state(path, "1x", orientation_query_result::failed, screen_orientation::portrait);
    check_state(path, "01", orientation_query_result::failed, screen_orientation::portrait);
    check_state(path, "0 1", orientation_query_result::failed, screen_orientation::portrait);
    check_state(path, "1                                                              ",
                orientation_query_result::failed, screen_orientation::portrait);
    require(bsp_308g::query_screen_orientation(orientation, directory) ==
            orientation_query_result::failed);
    require(orientation == screen_orientation::portrait);
    // 模拟模式绕过缺失/无效path，未设置立即失败且保留输出；关闭恢复真实读取。
    bsp_308g::set_screen_orientation_test(false);
    require(!bsp_308g::set_test_screen_orientation(screen_orientation::landscape));
    bsp_308g::set_screen_orientation_test(true);
    orientation = screen_orientation::landscape;
    require(bsp_308g::query_screen_orientation(orientation, nullptr) == orientation_query_result::failed &&
            orientation == screen_orientation::landscape);
    require(bsp_308g::set_test_screen_orientation(screen_orientation::portrait));
    require(bsp_308g::query_screen_orientation(orientation, nullptr) == orientation_query_result::ok &&
            orientation == screen_orientation::portrait);
    bsp_308g::set_screen_orientation_test(true); // 重复开启保留当前模拟方向。
    require(bsp_308g::query_screen_orientation(orientation, "missing") == orientation_query_result::ok);
    require(!bsp_308g::set_test_screen_orientation(static_cast<screen_orientation>(999)));
    std::thread writer([] {
        for (unsigned i = 0; i < 1000; ++i) {
            require(bsp_308g::set_test_screen_orientation(i % 2 ? screen_orientation::portrait : screen_orientation::landscape));
        }
    });
    for (unsigned i = 0; i < 1000; ++i) {
        require(bsp_308g::query_screen_orientation(orientation, nullptr) == orientation_query_result::ok);
    }
    writer.join();
    bsp_308g::set_screen_orientation_test(false);
    check_state(path, "1\n", orientation_query_result::ok, screen_orientation::landscape);
    bsp_308g::set_screen_orientation_test(true);
    require(bsp_308g::query_screen_orientation(orientation, path.c_str()) == orientation_query_result::failed);
    bsp_308g::set_screen_orientation_test(false);
    require(::unlink(path.c_str()) == 0);
    require(::rmdir(directory) == 0);
    return 0;
}

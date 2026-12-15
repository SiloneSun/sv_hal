#include "bsp/308g/screen_orientation.h"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <unistd.h>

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
    require(::unlink(path.c_str()) == 0);
    require(::rmdir(directory) == 0);
    return 0;
}

#include "display_geometry.h"
#include <cerrno>
#include <fcntl.h>
#include <linux/fb.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace bsp_308g {

bool query_panel_geometry(display_geometry& geometry, const char* path)
{
    if (!path || !*path) { return false; }
    int fd;
    do { fd = ::open(path, O_RDONLY | O_CLOEXEC); } while (fd < 0 && errno == EINTR);
    if (fd < 0) { return false; }
    fb_var_screeninfo variable{};
    int status;
    do { status = ::ioctl(fd, FBIOGET_VSCREENINFO, &variable); }
    while (status < 0 && errno == EINTR);
    // Linux close 返回错误后不重试同一个描述符。
    const bool closed = ::close(fd) == 0;
    if (status < 0 || !closed || !variable.xres || !variable.yres ||
        variable.xres_virtual < variable.xres || variable.yres_virtual < variable.yres ||
        variable.rotate != FB_ROTATE_UR) { return false; }
    // 不支持驱动旋转后的坐标系，不能将其冒充面板原生尺寸。
    geometry = {variable.xres, variable.yres};
    return true;
}

}

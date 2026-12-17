#include "bsp/308g/element_lifecycle_access.h"
#include "bsp/308g/raw_bitstream_file.h"
#include <cstdlib>
#include <string>
#include <vector>
#include <unistd.h>

namespace {
void check(bool condition)
{
    if (!condition) { std::abort(); }
    return;
}

// 生命周期为protected虚函数，基类不可直接构造；下游连接保持在测试期间。
// 使用真实raw写入器验证旧路径不会被公共源启停/预热重配暗中重新打开。
class element {
public:
    virtual ~element() = default;
    std::vector<element*> downstream;
protected:
    explicit element(int) {}
    virtual bool start() = 0;
    virtual bool stop() = 0;
};

class probe final : public element {
public:
    probe() : element(0) {}
    unsigned starts{0}, stops{0};
    bool running{false}, fail_start{false}, fail_stop{false};
protected:
    bool start() override {
        ++starts;
        if (fail_start) { return false; }
        running = true;
        return true;
    }
    bool stop() override {
        ++stops;
        if (fail_stop) { return false; }
        running = false;
        return true;
    }
};

class file_probe final : public element {
public:
    file_probe() : element(0) {}
    bsp_308g::raw_bitstream_file file;
    unsigned starts{0}, stops{0};
protected:
    bool start() override { ++starts; return file.start(); }
    bool stop() override { ++stops; return file.stop(); }
};
using control = bsp_308g::detail::element_lifecycle_access<element>;
}

int main()
{
    char directory[] = "/tmp/hal_single_element_XXXXXX";
    check(::mkdtemp(directory) != nullptr);
    const std::string old_path = std::string(directory) + "/old.h264";
    const std::string next_path = std::string(directory) + "/next.h264";
    probe sensor, isp, preview_scl, recording_scl, encoder, display;
    file_probe sink;
    sensor.downstream = {&isp};
    isp.downstream = {&preview_scl, &recording_scl};
    preview_scl.downstream = {&display};
    recording_scl.downstream = {&encoder};
    encoder.downstream = {&sink};

    // 与HAL一样，显式按消费者到源的顺序启动录制。
    check(sink.file.set_path(old_path));
    check(control::start_one(sink) && control::start_one(encoder) &&
          control::start_one(recording_scl) && control::start_one(isp) && control::start_one(sensor));
    check(sink.starts == 1 && sink.file.append("old", 3));
    check(control::stop_one(sensor) && control::stop_one(isp) && control::stop_one(recording_scl) &&
          control::stop_one(encoder) && control::stop_one(sink));
    check(sink.stops == 1 && ::unlink(old_path.c_str()) == 0);

    // 录像停止但保留绑定，反复启动/停止预览和公共源，不得触碰录像分支。
    for (unsigned i = 0; i < 3; ++i) {
        check(control::start_one(display) && control::start_one(preview_scl) &&
              control::start_one(isp) && control::start_one(sensor));
        check(!recording_scl.running && !encoder.running && sink.starts == 1);
        check(::access(old_path.c_str(), F_OK) != 0 && !sink.file.append("unexpected", 10));
        check(control::stop_one(sensor) && control::stop_one(isp) &&
              control::stop_one(preview_scl) && control::stop_one(display));
    }
    // 旋转的公共源/录像预热停启不持有录像运行申请，仍不得递归打开旧文件。
    check(control::start_one(recording_scl) && control::stop_one(recording_scl));
    check(control::start_one(isp) && control::start_one(sensor));
    check(control::stop_one(sensor) && control::stop_one(isp));
    check(sink.starts == 1 && sink.stops == 1 && encoder.starts == 1 && encoder.stops == 1);
    check(sink.file.set_path(next_path)); // fd未暗中重开，后续set_path必须仍可成功。
    check(control::start_one(sink) && sink.starts == 2 && sink.file.append("next", 4));
    check(control::stop_one(sink) && sink.stops == 2);
    check(::unlink(next_path.c_str()) == 0 && ::rmdir(directory) == 0);

    // 成员指针仍派发到真实派生节点；错误返回不能被访问桥伪装为成功。
    probe failed;
    failed.fail_start = true;
    check(!control::start_one(failed) && failed.starts == 1 && !failed.running);
    failed.fail_start = false;
    check(control::start_one(failed) && failed.running);
    failed.fail_stop = true;
    check(!control::stop_one(failed) && failed.running);
    failed.fail_stop = false;
    check(control::stop_one(failed) && !failed.running);
    return 0;
}

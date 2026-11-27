#include "bsp/test/scl.h"
#include "bsp/test/color_sensor.h"
#include "bsp/test/file_save.h"
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <thread>

namespace {
void check(bool ok, const char* message)
{
    if (!ok) { std::cerr << message << '\n'; std::exit(1); }
    return;
}

class collector final : public test_bsp::node {
public:
    collector() : node(true, false) {}
    int init() override { return 0; }
    int deinit() override { return 0; }
    int start() override { return 0; }
    int stop() override { return 0; }
    bool data_callback(const test_bsp::frame& value) override
    {
        last=value;
        ++received;
        return true;
    }
    test_bsp::frame last;
    unsigned received=0;
};
}

int main()
{
    auto scl=std::make_shared<test_bsp::scl>();
    auto a=std::make_shared<collector>(), b=std::make_shared<collector>();
    auto buffer=std::make_shared<test_bsp::frame_buffer>(3);
    buffer->bytes={16, 128, 240};
    std::weak_ptr<const test_bsp::frame_buffer> lifetime=buffer;
    test_bsp::frame value{buffer, 42, 123456};
    check(scl->start()!=0 && !scl->data_callback(value), "uninitialized SCL rejects start/data");
    check(scl->init()==0 && scl->init()==0, "SCL init is repeatable");
    check(scl->connect_next(a)==0 && scl->connect_next(b)==0, "SCL fanout binding");
    check(!scl->data_callback(value) && a->received==0, "initialized SCL waits for start");
    check(scl->start()==0 && scl->start()==0, "SCL start");
    check(!scl->data_callback({}) && a->received==0, "reject missing buffer");
    check(scl->deinit()!=0, "cannot deinit running SCL");
    check(scl->data_callback(value), "running SCL forwards frame");
    check(a->received==1 && b->received==1 && a->last.buffer==buffer && b->last.buffer==buffer,
          "both receivers share original buffer without image copy");
    check(a->last.sequence==42 && a->last.timestamp_us==123456 &&
          a->last.buffer->bytes==std::vector<std::uint8_t>{16, 128, 240},
          "SCL preserves metadata and pixels");
    check(scl->stop()==0 && scl->stop()==0 && !scl->data_callback(value) && a->received==1,
          "stopped SCL rejects frames");
    check(scl->disconnect_next(b)==0 && scl->start()==0 && scl->data_callback(value),
          "restart after removing a branch");
    check(a->received==2 && b->received==1, "disconnected receiver gets no frame");
    check(scl->stop()==0 && scl->disconnect_next(a)==0 && scl->deinit()==0 && scl->deinit()==0,
          "SCL cleanup");
    buffer.reset(); value.buffer.reset(); a->last.buffer.reset(); b->last.buffer.reset();
    check(lifetime.expired(), "SCL retains no frame after synchronous dsclatch");

    // 实际生产线程经过 SCL 到文件消费线程，确认绑定后的自动流转。
    namespace fs=std::filesystem;
    const auto path=fs::temp_directory_path() / ("hal-bsp-scl-"+
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+".yuv");
    auto source=std::make_shared<test_bsp::color_sensor>();
    auto file=std::make_shared<test_bsp::file_save>();
    check(source->init()==0 && scl->init()==0 && file->set_path(path.string())==0 && file->init()==0,
          "real chain init");
    check(source->connect_next(scl)==0 && scl->connect_next(file)==0 &&
          file->start()==0 && scl->start()==0 && source->start()==0, "real chain start");
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
    while (!file->statistics().written && std::chrono::steady_clock::now()<deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    check(source->stop()==0 && scl->stop()==0 && file->stop()==0, "real chain stop and drain");
    const auto stats=file->statistics();
    check(stats.written>0 && stats.written==source->produced() && stats.queued==0 &&
          fs::file_size(path)==stats.written*640*480*3/2, "all produced I420 frames reach file");
    check(scl->disconnect_next(file)==0 && source->disconnect_next(scl)==0 &&
          file->deinit()==0 && scl->deinit()==0 && source->deinit()==0, "real chain cleanup");
    fs::remove(path);
    std::cout << "BSP SCL passthrough checks passed.\n";
    return 0;
}

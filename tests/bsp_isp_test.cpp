#include "bsp/test/isp.h"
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
    auto isp=std::make_shared<test_bsp::isp>();
    auto a=std::make_shared<collector>(), b=std::make_shared<collector>();
    auto buffer=std::make_shared<test_bsp::frame_buffer>(3);
    buffer->bytes={16, 128, 240};
    std::weak_ptr<const test_bsp::frame_buffer> lifetime=buffer;
    test_bsp::frame value{buffer, 42, 123456};
    check(isp->start()!=0 && !isp->data_callback(value), "uninitialized ISP rejects start/data");
    check(isp->init()==0 && isp->init()==0, "ISP init is repeatable");
    check(isp->connect_next(a)==0 && isp->connect_next(b)==0, "ISP fanout binding");
    check(!isp->data_callback(value) && a->received==0, "initialized ISP waits for start");
    check(isp->start()==0 && isp->start()==0, "ISP start");
    check(!isp->data_callback({}) && a->received==0, "reject missing buffer");
    check(isp->deinit()!=0, "cannot deinit running ISP");
    check(isp->data_callback(value), "running ISP forwards frame");
    check(a->received==1 && b->received==1 && a->last.buffer==buffer && b->last.buffer==buffer,
          "both receivers share original buffer without image copy");
    check(a->last.sequence==42 && a->last.timestamp_us==123456 &&
          a->last.buffer->bytes==std::vector<std::uint8_t>{16, 128, 240},
          "ISP preserves metadata and pixels");
    check(isp->stop()==0 && isp->stop()==0 && !isp->data_callback(value) && a->received==1,
          "stopped ISP rejects frames");
    check(isp->disconnect_next(b)==0 && isp->start()==0 && isp->data_callback(value),
          "restart after removing a branch");
    check(a->received==2 && b->received==1, "disconnected receiver gets no frame");
    check(isp->stop()==0 && isp->disconnect_next(a)==0 && isp->deinit()==0 && isp->deinit()==0,
          "ISP cleanup");
    buffer.reset(); value.buffer.reset(); a->last.buffer.reset(); b->last.buffer.reset();
    check(lifetime.expired(), "ISP retains no frame after synchronous dispatch");

    // 实际生产线程经过 ISP 到文件消费线程，确认绑定后的自动流转。
    namespace fs=std::filesystem;
    const auto path=fs::temp_directory_path() / ("hal-bsp-isp-"+
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+".yuv");
    auto source=std::make_shared<test_bsp::color_sensor>();
    auto file=std::make_shared<test_bsp::file_save>();
    check(source->init()==0 && isp->init()==0 && file->set_path(path.string())==0 && file->init()==0,
          "real chain init");
    check(source->connect_next(isp)==0 && isp->connect_next(file)==0 &&
          file->start()==0 && isp->start()==0 && source->start()==0, "real chain start");
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
    while (!file->statistics().written && std::chrono::steady_clock::now()<deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    check(source->stop()==0 && isp->stop()==0 && file->stop()==0, "real chain stop and drain");
    const auto stats=file->statistics();
    check(stats.written>0 && stats.written==source->produced() && stats.queued==0 &&
          fs::file_size(path)==stats.written*640*480*3/2, "all produced I420 frames reach file");
    check(isp->disconnect_next(file)==0 && source->disconnect_next(isp)==0 &&
          file->deinit()==0 && isp->deinit()==0 && source->deinit()==0, "real chain cleanup");
    fs::remove(path);

    // 可先绑定下游再补上源；断开、源销毁后不能保留过期信息。
    auto first=std::make_shared<test_bsp::isp>();
    auto second=std::make_shared<test_bsp::isp>();
    auto output=std::make_shared<test_bsp::file_save>();
    auto media_source=std::make_shared<test_bsp::color_sensor>();
    auto another_source=std::make_shared<test_bsp::color_sensor>();
    check(first->init()==0 && second->init()==0 && media_source->init()==0 &&
          another_source->init()==0, "media chain init");
    check(second->connect_next(output)==0 && first->connect_next(second)==0,
          "bind media chain downstream first");
    test_bsp::media_info media{99,88,test_bsp::pixel_format::UNKNOWN,1,1};
    check(output->get_input_media_info(0,media)==-4 && media.width==99,"unbound media source");
    check(second->connect_next(first)!=0,"reject cyclic media binding");
    check(media_source->connect_next(first)==0 && output->get_input_media_info(0,media)==0 &&
          media.width==640 && media.height==480 && media.fps_num==30 && media.fps_den==1,
          "late upstream binding supplies downstream media info");
    check(another_source->connect_next(first)!=0 && output->get_input_media_info(0,media)==0,
          "reject second producer without damaging media info");
    check(media_source->disconnect_next(first)==0 && output->get_input_media_info(0,media)==-4 &&
          media.width==640,"disconnect invalidates transitive media query");
    check(another_source->connect_next(first)==0,"replace upstream after disconnect");
    another_source.reset();
    check(output->get_input_media_info(0,media)==-4,"expired source invalidates media info");
    check(second->disconnect_next(output)==0 && first->disconnect_next(second)==0 &&
          first->deinit()==0 && second->deinit()==0 && media_source->deinit()==0,"media chain cleanup");
    std::cout << "BSP ISP passthrough checks passed.\n";
    return 0;
}

#include "hal/hal_base_node.h"
#include <cstdlib>
#include <iostream>
namespace {
void check(bool ok) {
    if (!ok) { std::cerr << "Port media info check failed.\n"; std::exit(1); }
    return;
}
}

class probe final : public hal::node {
public:
    probe() : node(1, 2) {}
    bool fail=false;
    std::uint32_t output_width=1280;
    std::int8_t init() override { return 0; }
    std::int8_t deinit() override { return 0; }
protected:
    std::int32_t get_input_media_info(std::uint32_t index, hal::media_info& info) const override {
        if (index!=0) { return hal::CONTROL_INVALID_ARGUMENT; }
        info={1920,1080,hal::pixel_format::I420,30000,1001};
        return 0;
    }
    std::int32_t get_output_media_info(std::uint32_t index, hal::media_info& info) const override {
        if (index>1) { return hal::CONTROL_INVALID_ARGUMENT; }
        info={index==0 ? output_width : 640u, index==0 ? 720u : 480u,hal::pixel_format::I420,30,1};
        return fail ? hal::CONTROL_INVALID_STATE : 0;
    }
};
int main() {
    probe value;
    hal::media_info info;
    check(value.get_inport()->get_media_info(info)==0 && info.width==1920 && info.height==1080 && info.fps_num==30000 && info.fps_den==1001);
    check(value.get_outport(0)->get_media_info(info)==0 && info.width==1280 && info.height==720);
    check(value.get_outport(1)->get_media_info(info)==0 && info.width==640 && info.height==480 && info.format==hal::pixel_format::I420);
    value.output_width=800;
    check(value.get_outport()->get_media_info(info)==0 && info.width==800);
    value.fail=true;
    check(value.get_outport()->get_media_info(info)==hal::CONTROL_INVALID_STATE && info.width==800);
    value.fail=false;
    check(value.get_outport(1)->get_media_info(info)==0);
    hal::hal_node_port_out invalid(&value,2);
    check(invalid.get_media_info(info)==hal::CONTROL_INVALID_ARGUMENT && info.width==640);
    struct unsupported final : hal::node {
        unsupported() : node(1,1) {}
        std::int8_t init() override { return 0; }
        std::int8_t deinit() override { return 0; }
    } missing;
    check(missing.get_inport()->get_media_info(info)==hal::CONTROL_UNSUPPORTED && info.width==640);
    check(missing.get_outport()->get_media_info(info)==hal::CONTROL_UNSUPPORTED && info.width==640);
    hal::hal_node_port_in orphan(nullptr,0);
    check(orphan.get_media_info(info)==hal::CONTROL_INVALID_ARGUMENT);
}

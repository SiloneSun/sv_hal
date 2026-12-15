#include "demo.h"
#include "hal/hal_pipeline.h"
#include "hal/hal_frame_sink.h"
#include <chrono>
#include <cstdio>
#include <ctime>
#include <thread>
#include "utils/log.h"
#include "hal_media_info.h"

namespace {
// 节点先自行初始化，再交给 pipeline 登记和统一清理。
std::int8_t init_and_add(hal::pipeline& pipe, const std::string& name,
                        const std::shared_ptr<hal::node>& value)
{
    auto status=value->init();
    if (status!=0) { return status; }
    status=pipe.add_node(name,value);
    if (status!=0) { value->deinit(); }
    return status;
}
}

int run_demo(hal::node_factory& factory)
{
    auto sensor_result = factory.create_hal_adaptor(hal::HW_TYPE_SENSOR, hal::kDefaultNodeId);
    if (sensor_result.status != 0) { return sensor_result.status; }
    auto sensor = sensor_result.value;
    auto sink_result = factory.create_hal_adaptor(hal::HW_TYPE_FRAME_SINK, hal::kDefaultNodeId);
    if (sink_result.status != 0) { return sink_result.status; }
    auto sink = std::dynamic_pointer_cast<hal::hal_frame_sink>(sink_result.value);
    if (!sensor || !sink) {
        SV_LOG_WARN("app.demo", "This platform has not implemented the Sensor -> file demo.");
        return 0;
    }
    hal::pipeline pipeline;
    // I420 640x480，30 FPS，裸数据；每次 start 覆盖该文件。
    if (sink->set_path("capture.yuv")!=0 || init_and_add(pipeline,hal::make_node_name(hal::HW_TYPE_SENSOR, hal::kDefaultNodeId),sensor)!=0 ||
        init_and_add(pipeline,hal::make_node_name(hal::HW_TYPE_FRAME_SINK, hal::kDefaultNodeId),sink)!=0 || pipeline.init()!=0 ||
        pipeline.connect(sensor->get_outport(),sink->get_inport())!=0 || pipeline.start()!=0) {
        SV_LOG_ERROR("app.demo", "Pipeline setup/start failed.");
        return 1;
    }
    std::this_thread::sleep_for(std::chrono::seconds(3));
    if (pipeline.clear_nodes()!=0 || pipeline.deinit()!=0) { return 1; }
    SV_LOG_INFO("app.demo", "Stopped after 3 seconds; output: capture.yuv (I420, 640x480, nominal 30 FPS).");
    return 0;
}


int test_preview(hal::node_factory& factory)
{
    auto sensor_result = factory.create_hal_adaptor(hal::HW_TYPE_SENSOR, hal::kDefaultNodeId);
    if (sensor_result.status != 0) { return sensor_result.status; }
    auto sensor = sensor_result.value;
    SV_PTR_NULL_CHECK("app.demo", sensor, "Failed to create 'sensor' node");
    auto isp_result = factory.create_hal_adaptor(hal::HW_TYPE_ISP, hal::kDefaultNodeId);
    if (isp_result.status != 0) { return isp_result.status; }
    auto isp = isp_result.value;
    SV_PTR_NULL_CHECK("app.demo", isp, "Failed to create 'isp' node");
    auto scl_result = factory.create_hal_adaptor(hal::HW_TYPE_SCL, hal::kDefaultNodeId);
    if (scl_result.status != 0) { return scl_result.status; }
    auto scl = scl_result.value;
    SV_PTR_NULL_CHECK("app.demo", scl, "Failed to create 'scl' node");
    auto sink_result = factory.create_hal_adaptor(hal::HW_TYPE_FRAME_SINK, hal::kDefaultNodeId);
    if (sink_result.status != 0) { return sink_result.status; }
    auto sink = std::dynamic_pointer_cast<hal::hal_frame_sink>(sink_result.value);
    SV_PTR_NULL_CHECK("app.demo", sink, "Failed to create 'preview' node");

    hal::pipeline pipeline;
    
    SV_CHECK_AND_RETURN("app.demo", init_and_add(pipeline, hal::make_node_name(hal::HW_TYPE_SENSOR, hal::kDefaultNodeId), sensor), "Failed to add 'sensor' node");
    SV_CHECK_AND_RETURN("app.demo", init_and_add(pipeline, hal::make_node_name(hal::HW_TYPE_ISP, hal::kDefaultNodeId), isp), "Failed to add 'isp' node");
    SV_CHECK_AND_RETURN("app.demo", init_and_add(pipeline, hal::make_node_name(hal::HW_TYPE_SCL, hal::kDefaultNodeId), scl), "Failed to add 'scl' node");
    SV_CHECK_AND_RETURN("app.demo", init_and_add(pipeline, hal::make_node_name(hal::HW_TYPE_FRAME_SINK, hal::kDefaultNodeId), sink), "Failed to add 'preview' node");

    // scl->get_outport->set_output_crop

    // 查询当前时间，拼接为文件名
    auto now = std::chrono::system_clock::now();
    time_t t = std::chrono::system_clock::to_time_t(now);
    struct tm local_time{};
    SV_PTR_NULL_CHECK("app.demo", localtime_r(&t, &local_time), "Failed to get local time");
    char timestamp[32];
    if (std::strftime(timestamp, sizeof(timestamp), "%Y-%m-%d_%H-%M-%S", &local_time)==0) {
        SV_LOG_ERROR("app.demo", "Failed to format capture time");
        return 1;
    }
    char filename[100];
    // 同时还要拼接宽高信息，例如：capture_2023-10-10_10-10-10_640x480.yuv
    hal::media_info_t mi;
    SV_CHECK_AND_RETURN("app.demo", sensor->get_outport()->get_media_info(mi), "Failed to query sensor media info");
    const int length=std::snprintf(filename, sizeof(filename), "capture_%s_%ux%u.yuv",
        timestamp, static_cast<unsigned>(mi.width), static_cast<unsigned>(mi.height));
    if (length<0 || static_cast<std::size_t>(length)>=sizeof(filename)) {
        SV_LOG_ERROR("app.demo", "Failed to format capture filename");
        return 1;
    }
    SV_CHECK_AND_RETURN("app.demo", sink->set_path(filename), "Failed to set capture path");


    SV_CHECK_AND_RETURN("app.demo", pipeline.init(), "Pipeline initialization failed");
    SV_CHECK_AND_RETURN("app.demo", pipeline.connect(sensor->get_outport(), isp->get_inport()), "Failed to connect 'sensor' and 'isp'");
    SV_CHECK_AND_RETURN("app.demo", pipeline.connect(isp->get_outport(), scl->get_inport()), "Failed to connect 'isp' and 'scl'");
    SV_CHECK_AND_RETURN("app.demo", pipeline.connect(scl->get_outport(), sink->get_inport()), "Failed to connect 'scl' and 'preview'");
    SV_CHECK_AND_RETURN("app.demo", pipeline.start(), "Pipeline start failed");

    // 测试各个节点能否正常显示输出的media info
    const auto print_media_info=[](const char* name, const char* direction, const auto* port) {
        if (!port) {
            SV_LOG_DEBUG("app.demo", "%s %s: no port", name, direction);
            return;
        }
        hal::media_info_t info;
        const auto status=port->get_media_info(info);
        if (status!=hal::CONTROL_OK) {
            SV_LOG_ERROR("app.demo", "%s %s[%u]: media info query failed, status=%d",
                name, direction, static_cast<unsigned>(port->index()), static_cast<int>(status));
            return;
        }
        const char* format=info.format==hal::pixel_format::I420 ? "I420" : "UNKNOWN";
        SV_LOG_INFO("app.demo", "%s %s[%u]: %ux%u, format=%s, fps=%u/%u",
            name, direction, static_cast<unsigned>(port->index()),
            static_cast<unsigned>(info.width), static_cast<unsigned>(info.height), format,
            static_cast<unsigned>(info.fps_num), static_cast<unsigned>(info.fps_den));
        return;
    };
    const auto print_node_media_info=[&](const char* name, hal::node& value) {
        if (!value.get_inport()) { print_media_info(name, "input", value.get_inport()); }
        for (std::uint32_t i=0; auto* port=value.get_inport(i); ++i) {
            print_media_info(name, "input", port);
        }
        if (!value.get_outport()) { print_media_info(name, "output", value.get_outport()); }
        for (std::uint32_t i=0; auto* port=value.get_outport(i); ++i) {
            print_media_info(name, "output", port);
        }
        return;
    };
    print_node_media_info("sensor", *sensor);
    print_node_media_info("isp", *isp);
    print_node_media_info("scl", *scl);
    print_node_media_info("sink", *sink);


    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    while(1){
        std::chrono::steady_clock::time_point end = std::chrono::steady_clock::now();
        if(end - start >= std::chrono::seconds(3)) {
            break;
        }else{
            // do something
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }

    SV_CHECK_AND_RETURN("app.demo", pipeline.clear_nodes(), "Pipeline clear_nodes failed");
    SV_CHECK_AND_RETURN("app.demo", pipeline.deinit(), "Pipeline deinitialization failed");
    return 0;
}

#include "camera.h"
#include "hal/hal_node_factory.h"
#include "hal/hal_pipeline.h"
#include "hal/hal_frame_sink.h"
#include "utils/log.h"
#include <cstdio>
#include <ctime>

namespace sx_app {

camera::camera(hal::node_factory& factory) : m_factory(factory) {}

camera::~camera()
{
    // 正常路径显式调用 deinit，以便调用方处理错误；析构只尽力回收。
    if (deinit() != 0) {
        LOGD("Camera destructor: preview cleanup failed");
    }
}

int camera::init()
{
    if (m_initialized) { return hal::CONTROL_OK; }
    // 上一次初始化或清理失败后，先显式 deinit 成功，不能覆盖原 pipeline。
    if (m_preview_pipeline) { return hal::CONTROL_INVALID_STATE; }
    const int status = init_preview_part();
    if (status != 0) {
        const int cleanup_status = deinit();
        if (cleanup_status != 0) {
            LOGD("Camera initialization cleanup failed, status=%d", cleanup_status);
        }
        return status;
    }
    m_initialized = true;
    return hal::CONTROL_OK;
}

int camera::init_preview_part()
{
    m_preview_pipeline = std::make_unique<hal::pipeline>(m_factory.create_pipeline_backend());
    auto& pipeline = *m_preview_pipeline;
    int status = pipeline.init();
    if (status != 0) { return status; }

    // 节点先 init 再登记。Sensor/VIF 必须先初始化，ISP 才能识别模组和选择 IQ。
    const auto create_node = [&](hal::HW_TYPE type, const char* name) -> int {
        auto value = m_factory.create_hal_adaptor(type);
        if (!value) {
            LOGD("Camera: failed to create '%s' node", name);
            return hal::CONTROL_UNSUPPORTED;
        }
        int result = value->init();
        if (result == 0) {
            result = pipeline.add_node(name, value);
        }
        if (result != 0) {
            LOGD("Camera: failed to initialize/register '%s', status=%d", name, result);
            // 尚未登记的节点由本函数回收，已登记的节点由 pipeline 统一回收。
            const int cleanup_status = value->deinit();
            if (cleanup_status != 0) {
                LOGD("Camera: '%s' cleanup failed, status=%d", name, cleanup_status);
            }
        }
        return result;
    };

    status = create_node(hal::HW_TYPE_SENSOR, "sensor");
    if (status != 0) { return status; }
    status = create_node(hal::HW_TYPE_ISP, "isp");
    if (status != 0) { return status; }

    const auto sensor = pipeline.get_node("sensor");
    const auto isp = pipeline.get_node("isp");
    auto* output = sensor->get_outport(0);
    auto* input = isp->get_inport(0);
    if (!output || !input) {
        LOGD("Camera: Sensor output[0] or ISP input[0] unavailable");
        return hal::CONTROL_UNSUPPORTED;
    }
    status = pipeline.connect(output, input);
    if (status != 0) {
        LOGD("Camera: Sensor -> ISP connection failed, status=%d", status);
        return status;
    }
    // 先接好上游，再创建 SCL；初始化失败时清理仍沿原有上游拓扑执行。
    status = create_node(hal::HW_TYPE_SCL, "scl");
    if (status != 0) { return status; }
    const auto scl = pipeline.get_node("scl");
    output = isp->get_outport(0);
    input = scl->get_inport(0);
    if (!output || !input) {
        LOGD("Camera: ISP output[0] or SCL input[0] unavailable");
        return hal::CONTROL_UNSUPPORTED;
    }
    status = pipeline.connect(output, input);
    if (status != 0) {
        LOGD("Camera: ISP -> SCL connection failed, status=%d", status);
        return status;
    }
    status = create_node(hal::HW_TYPE_FRAME_SINK, "file");
    if (status != 0) { return status; }
    const auto sink = std::dynamic_pointer_cast<hal::hal_frame_sink>(pipeline.get_node("file"));
    if (!sink) {
        LOGD("Camera: factory FRAME_SINK does not implement hal_frame_sink");
        return hal::CONTROL_UNSUPPORTED;
    }
    output = scl->get_outport(0);
    input = sink->get_inport(0);
    if (!output || !input) { return hal::CONTROL_UNSUPPORTED; }
    hal::media_info media;
    status = output->get_media_info(media);
    if (status != 0) { return status; }
    if (media.format != hal::pixel_format::NV12 && media.format != hal::pixel_format::I420) {
        LOGD("Camera: unsupported capture file format");
        return hal::CONTROL_UNSUPPORTED;
    }
    const auto now = std::time(nullptr);
    std::tm local_time{};
    char timestamp[32];
    if (now == static_cast<std::time_t>(-1) || !localtime_r(&now, &local_time) ||
        std::strftime(timestamp, sizeof(timestamp), "%Y-%m-%d_%H-%M-%S", &local_time) == 0) {
        return hal::CONTROL_INVALID_STATE;
    }
    char filename[128];
    const int size = std::snprintf(filename, sizeof(filename), "capture_%s_%ux%u.yuv",
        timestamp, static_cast<unsigned>(media.width), static_cast<unsigned>(media.height));
    if (size < 0 || static_cast<std::size_t>(size) >= sizeof(filename)) {
        return hal::CONTROL_INVALID_STATE;
    }
    // 保存到运行目录；路径准备好以后 adaptor 才提供可绑定的 BSP file 输入口。
    status = sink->set_path(filename);
    if (status != 0) {
        LOGD("Camera: failed to prepare '%s', status=%d", filename, status);
        return status;
    }
    // App 只描述逻辑连接，是否经 pull 由 SCL adaptor 判断。
    status = pipeline.connect(output, input);
    if (status != 0) {
        LOGD("Camera: SCL -> file connection failed, status=%d", status);
        return status;
    }
    LOGD("Camera: Sensor -> ISP -> SCL -> file initialized, path=%s, format=%s", filename,
         media.format == hal::pixel_format::NV12 ? "NV12" : "I420");
    return hal::CONTROL_OK;
}

int camera::deinit()
{
    m_initialized = false;
    if (!m_preview_pipeline) { return hal::CONTROL_OK; }
    // clear_nodes 负责停止、拆链、节点反初始化及清空登记。
    // 清理失败保留 pipeline，允许调用方重试，禁止再次 start。
    int status = m_preview_pipeline->clear_nodes();
    if (status != 0) { return status; }
    status = m_preview_pipeline->deinit();
    if (status != 0) { return status; }
    m_preview_pipeline.reset();
    return hal::CONTROL_OK;
}

int camera::start()
{
    if (!m_initialized || !m_preview_pipeline) { return hal::CONTROL_INVALID_STATE; }
    return m_preview_pipeline->start();
}

int camera::stop()
{
    if (!m_preview_pipeline) { return hal::CONTROL_OK; }
    return m_preview_pipeline->stop();
}

}

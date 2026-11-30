#include "camera.h"
#include "hal/hal_node_factory.h"
#include "hal/hal_pipeline.h"
#include "hal/hal_linux_fb.h"
#include "utils/log.h"

namespace sx_app {

camera::camera(hal::node_factory& factory) : m_factory(factory) {}

camera::~camera()
{
    // 正常路径显式调用 deinit，以便调用方处理错误；析构只尽力回收。
    if (deinit() != 0) {
        LOGD("Camera destructor: preview cleanup failed");
    }
}

// 保留 camera 原有入口，当前只委托预览功能。
int camera::init() { return preparePreview(); }
int camera::start() { return startPreview(); }
int camera::stop() { return stopPreview(); }
int camera::deinit() { return releasePreview(); }

int camera::preparePreview()
{
    if (m_preview_prepared) { return hal::CONTROL_OK; }
    // 清理失败时保留原 pipeline，必须先 releasePreview 成功后重试。
    if (m_preview_pipeline) { return hal::CONTROL_INVALID_STATE; }
    const auto prepare = [&]() -> int {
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
        status = create_node(hal::HW_TYPE_LINUX_FB, "fb");
        if (status != 0) { return status; }
        const auto fb = std::dynamic_pointer_cast<hal::hal_linux_fb>(pipeline.get_node("fb"));
        if (!fb) {
            LOGD("Camera: factory LINUX_FB does not implement hal_linux_fb");
            return hal::CONTROL_UNSUPPORTED;
        }
        output = scl->get_outport(0);
        input = fb->get_inport(0);
        if (!output || !input) { return hal::CONTROL_UNSUPPORTED; }
        // App 只描述显示链路；软件取帧、格式转换及显存操作由 adaptor/BSP 完成。
        status = pipeline.connect(output, input);
        if (status != 0) {
            LOGD("Camera: SCL -> fb connection failed, status=%d", status);
            return status;
        }
        return hal::CONTROL_OK;
    };
    const int status = prepare();
    if (status != 0) {
        const int cleanup_status = releasePreview();
        if (cleanup_status != 0) {
            LOGD("Camera preparation cleanup failed, status=%d", cleanup_status);
        }
        return status;
    }
    m_preview_prepared = true;
    LOGD("Camera: Sensor -> ISP -> SCL -> fb prepared (not streaming)");
    return hal::CONTROL_OK;
}

int camera::releasePreview()
{
    m_preview_prepared = false;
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

int camera::startPreview()
{
    if (!m_preview_prepared || !m_preview_pipeline) { return hal::CONTROL_INVALID_STATE; }
    const int status = m_preview_pipeline->start();
    // 失败后底层可能已部分启停，要求先 release，不能继续按“已准备”启动。
    if (status != 0) { m_preview_prepared = false; }
    return status;
}

int camera::stopPreview()
{
    if (!m_preview_pipeline) { return hal::CONTROL_OK; }
    const int status = m_preview_pipeline->stop();
    if (status != 0) { m_preview_prepared = false; }
    return status;
}

}

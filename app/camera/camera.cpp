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
int camera::deinit()
{
    const int status = releasePreview();
    if (status != 0 || !m_pipeline) { return status; }
    // 相机整体退出才释放公共 pipeline；releasePreview 只释放预览申请。
    const int result = m_pipeline->deinit();
    if (result == 0) { m_pipeline.reset(); }
    return result;
}

int camera::preparePreview()
{
    if (m_preview_prepared) { return hal::CONTROL_OK; }
    if (!m_pipeline) {
        m_pipeline = std::make_unique<hal::pipeline>(m_factory.create_pipeline_backend());
        const int status = m_pipeline->init();
        if (status != 0) { m_pipeline.reset(); return status; }
    }
    const int status = m_pipeline->prepare_feature("preview",
        [&](hal::pipeline::resource_request& request) -> std::int8_t {
            const auto acquire = [&](hal::HW_TYPE type, const char* name) {
                return request.acquire_node(name, [&] { return m_factory.create_hal_adaptor(type); });
            };
            // 先初始化 Sensor，再初始化 ISP；连接上游后，下游才能取得媒体信息。
            auto result = acquire(hal::HW_TYPE_SENSOR, "sensor");
            if (result != 0) { return result; }
            result = acquire(hal::HW_TYPE_ISP, "isp");
            if (result != 0) { return result; }
            result = request.connect("sensor", 0, "isp", 0);
            if (result != 0) { return result; }
            result = acquire(hal::HW_TYPE_SCL, "scl");
            if (result != 0) { return result; }
            result = request.connect("isp", 0, "scl", 0);
            if (result != 0) { return result; }
            result = acquire(hal::HW_TYPE_LINUX_FB, "fb");
            if (result != 0) { return result; }
            if (!std::dynamic_pointer_cast<hal::hal_linux_fb>(m_pipeline->get_node("fb"))) {
                return hal::CONTROL_UNSUPPORTED;
            }
            return request.connect("scl", 0, "fb", 0);
        });
    if (status != 0) {
        // prepare 内部已经撤回本次操作；只反馈仍待重试的清理错误，不整图清理。
        const int cleanup = m_pipeline->feature_cleanup_status("preview");
        LOGD("Camera preparation failed, status=%d, cleanup=%d", status, cleanup);
        return status;
    }
    m_preview_prepared = true;
    LOGD("Camera: Sensor -> ISP -> SCL -> fb prepared (not streaming)");
    return hal::CONTROL_OK;
}

int camera::releasePreview()
{
    m_preview_prepared = false;
    return m_pipeline ? m_pipeline->release_feature("preview") : hal::CONTROL_OK;
}

int camera::startPreview()
{
    if (!m_preview_prepared || !m_pipeline) { return hal::CONTROL_INVALID_STATE; }
    const int status = m_pipeline->start_feature("preview");
    if (status != 0) { m_preview_prepared = false; }
    return status;
}

int camera::stopPreview()
{
    if (!m_pipeline) { return hal::CONTROL_OK; }
    const int status = m_pipeline->stop_feature("preview");
    if (status != 0) { m_preview_prepared = false; }
    return status;
}

}

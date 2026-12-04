#ifndef SX_APP_CAMERA_H
#define SX_APP_CAMERA_H

#include <memory>
#include "hal/hal_pipeline.h"
#include "hal/hardware_type.h"

namespace hal {
class node_factory;
}

namespace sx_app {

// 控制接口由调用方串行执行；业务只依赖 HAL，不识别具体平台节点。
class camera {
public:
    explicit camera(hal::node_factory& factory);
    ~camera();
    camera(const camera&) = delete;
    camera& operator=(const camera&) = delete;
    int init();
    int deinit();
    int start();
    int stop();

    // 功能生命周期：准备不出流；停止保留资源，可再次启动。
    int preparePreview();
    int startPreview();
    int stopPreview();
    int releasePreview();

private:
    // 固定业务步骤使用具名函数，便于追查调用关系、设置断点及增加日志。
    std::int8_t preparePreviewResources(hal::pipeline::resource_request& request);
    std::int8_t acquirePreviewNode(hal::pipeline::resource_request& request,
                                 hal::HW_TYPE type, const char* name);

    // 外部提供并持有工厂，其生命周期必须覆盖 camera。
    hal::node_factory& m_factory;
    // 相机各功能共用；预览仅持有自己的资源、运行申请。
    std::unique_ptr<hal::pipeline> m_pipeline;
    bool m_preview_prepared = false;
};

}
#endif

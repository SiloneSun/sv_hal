#ifndef SX_APP_CAMERA_H
#define SX_APP_CAMERA_H

#include <memory>

namespace hal {
class node_factory;
class pipeline;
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

private:
    int init_preview_part();

    // 外部提供并持有工厂，其生命周期必须覆盖 camera。
    hal::node_factory& m_factory;
    std::unique_ptr<hal::pipeline> m_preview_pipeline;
    bool m_initialized = false;
};

}
#endif

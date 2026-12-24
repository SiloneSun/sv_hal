#ifndef HAL_PIPELINE_PREVIEW_H
#define HAL_PIPELINE_PREVIEW_H
#include "hal_sensor.h"
#include "hal_scl.h"
#include <memory>
namespace hal {
class pipeline;
struct preview_preparation_state;
// service只声明预览意图，不提供节点清单、端口或平台类型。
struct preview_request {
    sensor_mode initial_source;
    scl_output_config fallback_output;
    bool preserve_source = false; // 编码运行等业务不允许换公共源时，由service明确要求。
};
// pipeline解析后暂存查询对象，保证同一次准备不重复创建显示节点。
// 只允许在同一App控制线程、同一次同步准备流程中使用；不是资源预留或跨线程授权。
// factory/pipeline须覆盖上下文寿命；不可复制，prepare调用后即消费（包括失败）。
class preview_preparation {
public:
    preview_preparation();
    ~preview_preparation();
    preview_preparation(preview_preparation&&) noexcept;
    preview_preparation& operator=(preview_preparation&&) noexcept;
    preview_preparation(const preview_preparation&) = delete;
    preview_preparation& operator=(const preview_preparation&) = delete;
    bool valid() const;
    sensor_mode source() const; // 给service执行旧业务协调，仅返回规格值，不暴露node。
private:
    friend class pipeline;
    std::unique_ptr<preview_preparation_state> m_state;
};
struct preview_result {
    sensor_mode source;
    scl_output_config output;
    scl_output_config release_output; // 之后重配仍须沿用的释放基线。
};
}
#endif

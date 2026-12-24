#ifndef SX_APP_BOARD_RECORDING_SERVICE_H
#define SX_APP_BOARD_RECORDING_SERVICE_H
#include "hal/hal_av_recorder.h"
#include "hal/hal_pipeline.h"
#include "hal/hal_node_factory.h"
namespace sx_app {
// App独立持有；仅在原控制线程调用，pipeline/factory寿命覆盖本对象。
class board_recording_service {
public:
    board_recording_service(hal::node_factory&, hal::pipeline&);
    ~board_recording_service();
    int start();
    int stop();
    int release(); // 即使文件失败也撤回资源；返回清理状态，错误保存在status。
    hal::av_recording_status status() const;
    bool resources_present() const;
private:
    hal::node_factory& factory;
    hal::pipeline& graph;
    hal::av_recording_status previous;
    std::uint64_t sequence = 0;
};
}
#endif

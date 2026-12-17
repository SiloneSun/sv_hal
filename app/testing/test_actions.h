#ifndef SX_APP_TEST_ACTIONS_H
#define SX_APP_TEST_ACTIONS_H
#include "test_control.h"
#include "app/control/camera_control.h"
#include <vector>

namespace sx_app {
// 新业务动作在这里登记条件、命令工厂和后置校验；Monkey不逐个switch业务接口。
// 描述及回调的寿命须覆盖runner，谓词只检查快照、不操作设备。
struct test_action {
    camera_operation operation;
    const char* name;
    bool (*eligible)(const camera_status&);
    camera_command (*command)(const test_config&);
    bool (*verify)(const camera_status& before, const camera_status& after);
};
using test_action_catalog = std::vector<test_action>;
const test_action_catalog& camera_test_actions();
const test_action* find_test_action(const test_action_catalog& actions, camera_operation operation);
bool healthy_test_state(const camera_control_snapshot& state);
std::string describe_test_state(const camera_control_snapshot& state);
// 固定算法版本及目录顺序。同种子+相同候选状态产生相同动作；不承诺硬件时序复现。
constexpr std::uint32_t kMonkeyAlgorithmVersion = 3;
class monkey_selector {
public:
    explicit monkey_selector(std::uint32_t seed = 1) : m_state(seed) {}
    const test_action* next(const test_action_catalog& actions, const camera_control_snapshot& state);
    std::uint32_t state() const { return m_state; }
private:
    std::uint32_t m_state;
};
}
#endif

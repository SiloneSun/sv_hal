#ifndef SX_APP_APPLICATION_CONTROLLER_H
#define SX_APP_APPLICATION_CONTROLLER_H
#include "application_control.h"
#include <memory>
#include <mutex>
#include <condition_variable>
#include <thread>
namespace sx_app {
class gimbal_controller;

// App的统一命令接收与业务分发对象，具体实现application_control接口。
//
// 向上：main创建本对象，将application_control引用交给Web服务；以后HID/IPC等
//       协议入口也可以提交相同的App命令。协议模块不直接获取或控制设备对象。
// 向下：相机命令交给camera_control（当前实现为camera_controller），测试命令
//       交给test_control（当前实现为test_runner），云台命令交给私有gimbal_controller。
//       相机/云台模块再调用HAL；本类不解释HTTP、智云协议或芯片接口。
//
// 线程：本类不创建统一硬件执行线程。相机硬件由main循环process_one执行，
//       测试由main循环tick推进，云台串口由gimbal_controller自己的线程执行。
//       提交和查询可由协议线程调用；提交不等待异步硬件动作完成，但仍可能等待
//       对应模块的锁或测试准备检查，不保证无等待，也不保证硬实时。
//
// 所有权：借用相机/测试控制器，私有拥有云台控制器；不向上提供设备获取接口。
class application_controller final : public application_control {
public:
    // App内部初始化顺序：无参数构造→逐项push已支持能力→start→启动协议前端。
    // 构造不创建云台线程、不访问硬件；未接入的能力查询/提交明确不可用。
    application_controller();
    ~application_controller() override;

    // 仅构造线程在start之前调用；借用对象寿命覆盖本controller及所有协议访问。
    // 同一借用入口重复接入幂等；不同入口不得覆盖已接入模块，返回RESOURCE_BUSY。
    // start之后或close之后拒绝push，不提供运行期替换或动态接入。
    int push_camera(camera_control& camera);
    int push_tests(test_control& tests);
    int push_uac(uac_control& audio);
    // 保留原所有权：HAL设备移交内部gimbal_controller；不打开串口/使能电机。
    // null设备返回INVALID_ARGUMENT；未提供设备时直接不调用本接口。
    // device按值转移所有权，接入失败也会销毁本次传入设备，不覆盖旧设备。
    // 配置错误/线程创建异常沿原构造路径抛出，已接入的其他模块保持。
    int push_gimbal(std::unique_ptr<hal::gimbal_hal> device, gimbal_timing timing = {});
    // 冻结初始能力集合并开放提交；允许部分能力或空集合，重复start幂等。
    // close后不可重启；调用者必须先完成push再启动协议线程。
    int start();

    enum class capability { camera, tests, gimbal, uac };
    // 仅预留App内部管理接口，未开放到application_control/Web/USB协议。
    // 当前总是返回UNSUPPORTED且无副作用，不表示完成撤销，不检查/停止业务。
    // 后续实现须保留：运行/排队/执行/清理/独占时返回忙，prepared可撤销。
    int revoke(capability module);

    // 向上：Web等协议入口提交预览/录像/能力查询等相机命令。
    // 向下：camera.submit(command)，当前由camera_controller保存命令并入队，
    //       后续main调用其process_one才执行camera业务函数。
    // 返回submission：accepted/id只说明接收成功；执行结果用query_camera_command_result(id)查询。
    // App关闭后返回closed；其他拒绝原因（忙、队列满等）沿用相机控制器结果。
    submission submit(const camera_command& command) override;

    // 可选音频入口：协议/USB线程仅入队，main的uac_service::tick实际启停pipeline。
    // audio由App组装时借用，寿命覆盖本对象；本类不承担PCM搬运或USB线程收尾。
    uac_submission submit(const uac_command& command) override;
    std::optional<uac_result> query_uac_command_result(std::uint64_t id) const override;
    uac_snapshot query_uac_status() const override;

    // 向上：协议入口请求启动生命周期/Monkey等测试，command.config指定参数。
    // 向下：tests->start_test(config)检查条件、建立任务；main的tests.tick后续推进。
    // 返回test_submission：accepted/id是任务编号，任务进度/结果用query_test_status查询。
    // 无测试服务或App已关闭时返回unavailable；不等待整个测试完成。
    test_submission submit(const start_test_command& command) override;

    // 向上：协议入口请求停止指定测试任务，command.id必须对应当前活动任务。
    // 向下：tests->stop_test(id)登记停止请求；后续tick完成当前步骤和清理。
    // true只表示停止请求被接受，不代表测试和清理已经结束；查询query_test_status确认。
    // false表示App关闭、无测试服务、编号不符或任务已不活动。
    bool submit(const stop_test_command& command) override;

    // 向上：协议入口提交云台App命令，本类按operation调用下方私有业务函数。
    // 向下：只调用内部gimbal_controller，不在协议线程等待串口。
    // 返回gimbal_command_reply：status为本次接收/输入更新结果；离散命令的id
    //       对应异步请求，完成结果用query_gimbal_status查询；acquire的token是控制凭据。
    // input/relinquish同步更新内部控制状态，但不等于机械动作完成。
    // 无云台时返回UNSUPPORTED；App关闭后返回INVALID_STATE。
    gimbal_command_reply submit(const gimbal_command& command) override;

    // 向上：协议入口用“相机提交”返回的id查结果；不是云台或测试任务编号。
    // 向下：camera.query(id)，返回排队/执行中/完成/取消状态及已发布结果。
    // nullopt表示编号不存在或已超出结果保留窗口，不能据此自动重发命令。
    // 只读查询；App关闭后仍可查现有结果，前提是本对象及借用对象仍存活。
    std::optional<camera_result> query_camera_command_result(std::uint64_t id) const override;

    // 向上：协议入口展示相机状态、队列状态及可尝试的操作。
    // 向下：camera.query_status()，再把App接收开关合并到快照accepting字段。
    // 读取缓存快照，不直接访问相机硬件；执行期间可能是上次发布的状态，
    // 应结合忙标记判断。查询与后续提交之间状态仍可变化，不代表资源已预留。
    camera_control_snapshot query_camera_status() const override;

    // 向上：协议入口读取当前/最近测试任务的进度、失败原因和清理结果。
    // 向下：tests->test_status()；未配置测试模块时返回nullopt。
    // 查询不会启动/停止测试；App关闭后也不把已有任务结果清空。
    std::optional<test_snapshot> query_test_status() const override;

    // 向上：协议入口展示云台能力、控制权占用、通信状态及最近完成/取消请求。
    // 向下：gimbal->snapshot()读取控制器缓存，不在这里发串口状态查询。
    // 需要重新读取电机状态时应提交refresh命令；请求应答不等于机械动作完成。
    // 结果只保留最近标识；无HAL设备时快照supported=false。
    gimbal_snapshot query_gimbal_status() const override;

    // 调用者：main等生命周期管理者串行调用；不是由Web的普通业务按钮调用。
    // 顺序：拒绝新提交 -> 在App锁外关闭云台线程（尽力停速/释放通信）
    //       -> 等待此前已经接收、但尚未从submit返回的调用全部结束。
    // 等待的是提交调用，不是相机队列执行完毕或测试任务结束；后两者仍由main清理。
    // 正常退出先stop Web并等待回调退出，完成测试清理，再close App，最后清理相机。
    // 可重复串行调用；不能在一个尚未返回的submit调用内部反过来调用close，
    // 否则会等待自身。close返回void，不能将其返回视为机械停止成功证明。
    void close();

private:
    // submit入口的内部作用域保护：构造时尝试登记接收，正常返回/异常展开时
    // 自动endSubmission；避免调用方遗漏归还in_flight计数。不是设备控制锁。
    class submission_guard;

    // 仅供submission_guard调用：短暂持mutex检查accepting并增加在途提交计数。
    // false表示尚未start或关闭已开始；成功后立即释放锁，不持锁调用下游业务模块。
    bool beginSubmission();

    // 仅供submission_guard析构调用：归还一次提交计数；最后一个结束时唤醒close。
    // 表示submit调用结束，不表示异步硬件请求已经完成。
    void endSubmission();

    // 内部只读辅助函数：在锁内读取App是否还接收请求，供query_camera_status使用。
    bool isAccepting() const;

    // 以下函数只由submit(gimbal_command)分发调用，不直接暴露给Web。
    // initialize/release/enable/recenter/turn_back/stop/refresh均向gimbal->submit提交离散命令；
    // 返回的status/id表示接收结果，后续由云台线程调用HAL执行，再发布完成状态。

    // 申请初始化通信。内部云台线程调用HAL initialize，成功后请求三轴零速；
    // 不自动使能电机、不控制物理供电，供电须预先就绪。
    gimbal_command_reply initializeGimbal();

    // 请求释放通信。内部调用HAL deinitialize，释放前尽力停手动速度；
    // 不自动折叠或物理断电，也不触碰相机资源。
    gimbal_command_reply releaseGimbal();

    // 请求开启/关闭电机，enabled映射为内部enable/disable操作；
    // 云台线程调用HAL enable_motors，接收成功不表示电机已完成动作。
    gimbal_command_reply enableGimbal(bool enabled);

    // 请求回中，内部调用HAL recenter；命令应答不代表机械回中已完成。
    gimbal_command_reply recenterGimbal();

    // 请求前后朝向切换，由云台线程调用HAL turn_back；应答不代表机械完成。
    gimbal_command_reply turnBackGimbal();

    // 请求停止手动移动，内部撤销旧输入并优先处理停止，最终调用HAL stop_motion。
    // 无法打断已发出的串口事务；失败时保留停止未确认，不宣称机械已静止。
    gimbal_command_reply stopGimbal();

    // 请求刷新设备状态，内部云台线程调用HAL refresh_status并更新缓存；
    // 与只读的query_gimbal_status不同，这会实际进行串口交互。
    gimbal_command_reply refreshGimbal();

    // 向gimbal->acquire申请独占摇杆控制凭据；当前可用时返回status=OK及非零token。
    // 控制权被占用、设备状态不允许等返回WOULD_BLOCK，不等待其他控制者释放。
    gimbal_command_reply acquireGimbal();

    // 将App命令的token、递增sequence、三轴输入和速度比例交给gimbal->input。
    // 内部检查有效期和旧序号，计算“轴偏移×速度比例”、更新最新输入并续期；
    // 默认超过500ms未续期会请求停止。返回成功仅说明输入被接受，不等串口发送。
    gimbal_command_reply updateGimbalJoystick(const gimbal_command& command);

    // token=0返回INVALID_ARGUMENT；否则通知gimbal->relinquish归还对应控制权。
    // 匹配当前凭据时撤销输入并请求停止；旧凭据无操作，不能停止新控制者。
    // 非零旧凭据也返回OK，表示归还通知已处理，不表示机械已停止。
    gimbal_command_reply relinquishGimbal(std::uint64_t token);

    template<class T> int push_borrowed(T*& target, T& value);
    struct control_entries {
        camera_control* camera;
        test_control* tests;
        uac_control* audio;
        gimbal_controller* gimbal;
    };
    // 查询也在锁内获取入口快照，不与初始化写入指针产生数据竞争。
    // 模块不撤销/替换，对象寿命由App保证，锁外可安全调用。
    control_entries entries() const;

    // 借用音频入口；init逐项接入，运行期撤销/重接仍待后续设计。
    uac_control* audio = nullptr;
    // 借用相机调度接口，实际对象由main持有；本类不调用其close/析构或硬件清理。
    camera_control* camera = nullptr;
    // 借用可选测试接口；主循环负责tick及退出时的测试清理。
    test_control* tests = nullptr;
    // 独占拥有App内部云台业务对象；该对象再拥有HAL设备和串口工作线程。
    std::unique_ptr<gimbal_controller> gimbal;
    // 保护能力接入、入口快照和接收计数；不跨下游业务调用持锁。
    mutable std::mutex mutex;
    const std::thread::id init_thread;
    bool frozen{false}; // start后集合固定；撤销预留接口目前不会改变它。
    bool closed{false}; // close后禁止重新start/push。
    bool accepting{false}; // close开始后置false，拒绝所有新的submit。
    std::size_t in_flight{0}; // 已接收但尚未从submit返回的调用数，不是硬件排队数。
    std::condition_variable submissions_finished; // 最后一次在途提交结束时唤醒close。
};
}
#endif

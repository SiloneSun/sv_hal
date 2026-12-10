# sv_hal 项目设计与代码规则

创建日期：2026-12-01

本文是本项目后续设计、实现和审查的规则依据。开发者及 AI agent 在工作前必须阅读；涉及新增能力、接口或生命周期调整时，应据此检查职责边界。

## 1. 使用及维护方式

- 用户当前明确指令优先于本文；同时遵守适用的全局规则。全局规则位于 `/home/sunxilong/work/tftp/my_doc/my_documents/rule.md`。
- 修改架构前，先理解用户意图、说明方案和影响，获得确认后再实现。不能因为现有实现方便，就擅自改变已确认的职责划分。
- 新增或调整的规则须经用户确认，并及时更新本文；历史规则被替代时应说明原因，避免留下互相矛盾的条款。
- 区分“已确认约束”“设计方向”“待确认事项”和“当前实现”。记录设计不代表代码已经实现。
- 不擅自执行 git add、commit、push。修改前提醒用户检查仓库状态，保留已有改动。
- 本仓库位于 `/home/sunxilong/work/sxcode` 下，不在宿主环境执行编译；由用户在 Docker 中编译。可以进行静态检查和 `git diff --check`，不得将静态检查写成编译或上板通过。

### 1.1 具名函数与 lambda 的使用

- 有明确职责、固定使用逻辑的业务步骤，优先抽成具名函数，即使当前只调用一次，也应便于搜索调用关系、设置断点和增加日志。
- 函数内部临时使用的简短筛选、比较和局部辅助操作可以使用 lambda，不禁止 lambda 本身。
- 需要多个步骤、独立错误处理或多层嵌套的 lambda，应检查是否适合提取为具名函数。
- 回调接口处可以保留仅转发具名函数的简短 lambda，不为消除 lambda 引入额外继承层或改变既有生命周期规则。
- camera 的预览准备流程位于 `preparePreviewResources()`，节点申请入口为 `acquireCameraNode()`；`preparePreview()` 负责准备阶段的状态和结果处理。

### 1.2 HAL 内部并发保护

- 已确认原则：HAL 自身负责内部状态与控制时序的同步，不能假定 app 会替 HAL 加锁。但加锁不替代状态检查，也不保证任意调用顺序都能成功。
- 当前实现范围是 `hal::pipeline`：控制入口互斥，同一时刻的竞争调用或回调重入返回 `CONTROL_WOULD_BLOCK`，不排队等待前一控制操作完成。调用方按业务决定重试，不能将忙误认为操作已完成。
- 节点表、拓扑、资源申请及运行申请记录由状态 mutex 保护，查询返回调用当时的状态快照；查询结果不保证节点之后一直初始化或运行。
- 调用资源准备回调、factory、adaptor/BSP 启停/绑定/反初始化及节点析构时释放状态锁，但保留控制权，避免底层线程查询 pipeline 与 stop/join 相互等待。内部辅助函数不再次获取控制权。
- `resource_request` 只能在本次同步准备回调的线程和作用域内使用，不得保存后异步使用，也不得在创建回调中嵌套申请。节点归属采用原子操作，禁止同一节点同时登记到两个 pipeline。
- 对象生命周期仍由调用方保证：销毁 pipeline 前应结束外部并发访问。析构仅尽力清理；底层清理失败不代表硬件已被成功释放，应优先显式 release/clear 并处理错误。
- 尚未覆盖：直接调用 node 虚函数生命周期、media info、customer_process 及具体 adaptor 能力的并发安全，不能因为 pipeline 已加锁就声称整个 HAL 已线程安全。camera 属于 app，其自身业务状态仍要求调用方串行控制。
- 新增 `tests/pipeline_concurrency_test.cpp` 覆盖控制竞争、查询、回调重入、stop 等待查询线程、request 线程限制及析构查询；按仓库规则尚未编译或执行。

## 2. 分层职责：已确认约束

项目采用 `app → hal → hal_adaptor → bsp` 的分层架构。

| 层级 | 职责 |
| --- | --- |
| app | 定义业务功能、申请所需能力、描述逻辑链路及业务启停时机 |
| hal | 定义通用节点能力、逻辑端口、连接关系以及链路控制规则 |
| hal_adaptor | 实现 HAL 接口，组合 BSP 能力，处理平台差异 |
| bsp | 提供具体硬件或软件模块实现，可复用现有 sv_element |

- HAL 不依赖 SigmaStar 或其他具体平台的接口、类型及实现头文件。
- 平台选择通过构建配置完成，通用 app 不直接创建具体平台的 adaptor。
- 可以依赖 sv_element，因为它封装了 308G 平台能力；不可以依赖 sv_stream_demo，因为它是另一个独立应用。不得包含其头文件、转发包含其 cpp 或使用其源码构建路径。详见 [hal_demo2/rule.md](../../rule.md)。
- 不为接入 HAL 修改原有 sv_element 或 sv_stream_demo；参考另一应用的代码须复制或重新实现到本项目，保留来源信息并独立维护。
- HAL 不接管图像缓冲的生产、搬运和消费。平台要求的软件取帧、队列、内存池、转换等工作由 adaptor/BSP 承担。
- 缓冲布局对齐由 adaptor 根据平台及下游需要决定，通过 BSP 参数配置，不向 app/HAL 暴露平台特有的 align_32。BSP configure_scl_output 显式接收该参数；308G 初始策略仍为 false，后续修改缩放/裁切时保留端口已有对齐设置。缓冲对齐不等同于有效图像宽高约束。
- 图像处理须考虑拷贝次数、内存池、带宽和缓冲使用权，避免无界队列及不必要的整帧复制。具体队列容量、池容量及丢帧规则按模块约定，不能随意扩大为所有模块的统一规则。

## 3. 节点、端口和平台能力：已确认约束

- 保留输入、输出 port 的概念。HAL 描述业务需要的逻辑连接，adaptor 负责实际平台绑定。
- 通用 sensor、isp、scl 等抽象不能武断地固定为一进一出；实际可用端口由具体实现提供，不支持的端口应明确返回不可用。
- media info 属于端口，至少区分输入与输出的宽高、像素格式、帧率。节点改变格式、缩放或裁剪时，输出信息必须反映实际结果，不能无条件照抄上游。
- 通用、可预见的能力通过明确接口提供。平台客制化能力可经节点的 `customer_process` 透传，HAL 不解释平台私有协议；不得据此声称已有完整的二进制兼容保证。
- REALTIME、FRAME_BASE、自动或手动缓冲流转属于平台适配细节，不要求 app 直接编排 pull 节点。
- 同一硬件模块可能同时支持多种流转方式，不能用单一布尔标记替代实际连接兼容性判断。
- SCL 的隐藏 pull 按输出端口管理；同一输出口的多个软件消费者应复用该口的 pull，不能默认每个消费者都新建一个。
- 显示节点负责显示；需要统一作用于所有下游的图像处理，应由适当的上游处理节点承担。

## 4. 业务功能与资源生命周期：已确认约束

- 相机业务封装在 `sx_app::camera` 及相关业务模块内，main 负责入口与信号处理等应用控制，不堆积相机链路细节。
- 业务功能采用 prepare、start、stop、release 四个阶段。预览对应 `preparePreview()`、`startPreview()`、`stopPreview()`、`releasePreview()`。
- prepare 负责资源准备及逻辑连接，不得仅因节点初始化或连接就向业务下游送帧；start 才使能实际数据流。
- stop 停止该功能的数据流并保留可再次启动所需资源；release 释放该功能申请的资源。具体平台可以在内部调整资源申请时机，但不能破坏上述 app 可观察语义。
- 预览与录像等功能应能够独立准备和启动，不能要求先开启预览才能录像。
- 同一台相机的预览和录像共用同一个 pipeline；当前共享设计不扩展到跨 pipeline 共享同一节点。
- prepare/release 管理资源申请，start/stop 管理实际运行，两种使用关系必须分别维护，不能共用一个计数替代。
- prepare 失败必须在内部撤回本次已经成功执行的申请和操作，不能要求调用方再调用 release 才纠正本次引用计数。若回退本身失败，必须保留可重试的清理记录并明确反馈，不能假报已回收。
- 一个功能停止或释放时，不得停止、拆除或反初始化其他功能仍在使用的公共资源。
- 对象的智能指针引用、资源是否初始化、资源是否运行是不同概念，不能仅凭 `shared_ptr` 仍然存在判断资源可用。

## 5. factory 与 pipeline：已确认原则及设计方向

### 5.1 已确认原则

- node factory 与 pipeline 保持独立。一个 factory 可以为不同 pipeline 创建节点，不得固定绑定成一个不可分离的对象。
- 允许在业务操作中临时组合 factory 和 pipeline：先按节点标识查询，再按需创建并登记。
- 节点名称与实例必须保持明确对应；不得用同一个名字悄悄替换为另一实例。节点类型本身不能唯一标识多个同类硬件资源。
- HAL 负责逻辑拓扑和顺序，平台 backend 只执行必要的平台操作，不能与 HAL 各自维护互相矛盾的业务拓扑。

### 5.2 已确认的节点及连接共享规则

1. pipeline 记录节点被业务功能申请的次数。
2. prepare 时查询节点：不存在则创建并登记，已有则复用并增加本功能的申请记录。
3. release 时释放本功能的申请；没有任何功能依赖时，才进入拆链、反初始化及移除登记的清理流程。

- 节点与连接分别维护业务引用计数，并记录申请归属；同一功能重复 prepare 或 release 不得造成重复增加或扣减。
- 节点按 pipeline 内唯一名称标识；连接按“上游节点、输出口、下游节点、输入口”四项标识。不同输入口的连接不能混为一条。
- 连接计数归零后才断开该连接；两个端点仍有节点引用，不代表它们之间的每一条连接仍然需要保留。
- 节点计数归零后，确认已经停止且相关连接已经解除，才执行 deinit 并移除登记。计数归零不等于清理已经成功。
- 上述计数属于 prepare/release 的资源管理，不能代替 start/stop 的运行使用关系。
- prepare 失败时，仅撤回本次成功取得的申请；连接解除失败时，不得继续销毁仍依赖该连接的节点，须保留可重试的清理记录。

方案演进：最初评估过只按节点计数、随节点归零拆链的简化方式；由于同一节点可能有多个输入口，不同功能可能使用不同端口连接，即使两端节点仍被使用，某一条连接也可能需要单独释放。因此确认节点、连接分别计数，不采用仅节点计数的方案。

这不是将 `shared_ptr::use_count()` 用作业务计数的要求，也不是对旧 `add_node()`、`clear_nodes()` 已具备共享能力的描述。当前已新增按功能 prepare/release 的初步实现，使用功能申请集合的大小表示计数；已增加按功能运行控制，并将 camera 预览接入；尚未编译或执行测试。

初步接口位于 `hal/hal_pipeline.h`，实现位于 `hal/hal_pipeline_resources.cpp`：`prepare_feature` 同步调用资源申请回调，通过 `resource_request::acquire_node`、`connect` 申请节点及具体端口连接；`release_feature` 撤回该功能的申请。创建回调由调用方提供，pipeline 不持有 factory。失败自动回退；准备原始错误通过返回值反馈，回退是否失败须另查 `feature_cleanup_status`。回退失败时保留未完成的申请记录，禁止新准备，允许重试释放。

当前阶段禁止将按功能接口与旧手动登记、连接、整图启停或整组清理混用。camera 的预览已改用功能名称 `preview` 进行四阶段控制，公共 `m_pipeline` 由 camera 持有，releasePreview 不再销毁整个 pipeline。节点同名代表同一配置资源，尚不提供自动配置兼容性检查。

运行管理位于 `start_feature`、`stop_feature`：按节点记录独立的运行申请集合，首次运行申请通过 backend 或节点接口启动，最后一个运行申请释放时才停止。启动按下游到上游、停止按上游到下游执行。启动失败包括对失败节点本身的停止尝试；失败记录保留，必须 release 后重新 prepare，不允许直接重启。停止失败保留未完成的运行申请及其下游，允许重试。资源释放会先停止本功能。

动态操作规则（2026-12-08 修订）：HAL 不因其他功能存在运行申请而整体拒绝 prepare/release。资源申请可复用已有节点及连接；新增绑定由 adaptor 判断具体操作是否支持。release 先停止本功能，再逐项撤回其资源申请；其他功能仍使用的节点与连接保留，不停流、不解绑、不 deinit。最后一个节点申请释放前另检查该节点没有运行申请。平台确实无法完成的操作返回错误并保留必要清理记录，禁止为完成新功能擅自停止旧功能。

当前 308G 落地范围：SCL 运行中可查询配置、配置未连接且无 pull 的输出口，并在空闲输出口新增硬件绑定；停止独立下游后可以拆除相应硬件绑定。口 0 的预览 pull 不因口 1 的录像分支被重启或销毁。运行中对已有消费者的输出口新增绑定暂返回 WOULD_BLOCK；软件 pull 分支动态新增/拆除仍返回 UNSUPPORTED，不能将硬件分支的支持描述为任意动态拓扑均已支持。

### 5.3 实现前必须确认的问题

以下是评估提出的必要问题，尚未全部敲定，不能擅自选定方案后直接实现：

- 申请归属：初步实现使用字符串功能名称，重复 prepare/release 幂等；后续接入业务时继续核对功能标识规则。
- 连接共享：初步实现按具体端口连接记录功能归属，重复申请复用绑定；后续接入平台时需验证错误路径。
- 运行共享：初步实现按节点记录功能运行申请，尚待编译、测试和平台验证；节点级启停不等于提供每个输入输出口的独立流量开关。
- 配置兼容：复用前如何处理分辨率、帧率、格式或 sensor 模式冲突？不能未经协商修改其他功能正在使用的配置。
- 动态操作：已确认按具体操作处理，见第 5.2、17 节；软件 pull 的动态订阅、共享配置冲突及更多平台场景仍需继续设计。
- 失败处理：prepare 部分失败时如何仅撤回本次申请；拆链或 deinit 失败时如何保留记录并允许重试？

建议按上述问题逐项确认后再修改共享管理代码，不要只增加一个整数计数器就宣布共享功能完成。

## 6. 当前实现与设计目标的区别

截至本文创建时，关键入口如下：

| 文件 | 作用及当前边界 |
| --- | --- |
| `app/camera/camera.h`、`camera.cpp` | camera 持有公共 pipeline，预览按功能申请 sensor、isp、scl、fb；release 只释放预览申请，deinit 才释放公共 pipeline |
| `hal/hal_pipeline.h`、`hal_pipeline.cpp` | 节点登记、拓扑、连接及整图启停；当前节点只归属一个 pipeline，运行时不能任意增加连接 |
| `hal/hal_pipeline_resources.cpp` | 按功能节点及连接申请、运行申请、自动回退和重试释放；已接入 camera，尚未验证运行 |
| `tests/pipeline_resource_test.cpp` | 软件节点测试共享连接、多输入口拆链、准备失败、回退失败、共享启停及 backend 委托；尚未编译、执行 |
| `hal/hal_node_factory.h` | 平台无关节点工厂接口；具体创建由 adaptor 实现 |
| `hal/hal_pipeline_backend.h` | 可选的平台执行接口，未提供 backend 的平台可直接调用节点接口 |
| `hal_adaptor/sigma/` | SigmaStar 平台适配及底层能力组合 |
| `bsp/308g/` | 本项目新增的平台封装和节点，不修改原有 sv_element |

当前 `pipeline.clear_nodes()` 会停止、拆链、调用节点 deinit 并清空登记；`pipeline.deinit()` 只处理 pipeline 自身状态。共享管理落地前，不能直接对含有其他功能资源的 pipeline 调用整组清理。

当前 start 按下游到上游执行，stop 按上游到下游执行。按功能控制沿用该顺序，并通过运行申请保护其他仍在运行的节点；节点共享场景的实际平台行为仍须验证。

## 7. 容易疏漏的点

- 同一个 factory 能服务两个 pipeline，不等于同一个 node 目前能加入两个 pipeline。
- 节点仍有引用不代表硬件没有被 deinit；资源使用计数必须与实际生命周期操作配套。
- 节点共享、连接共享、运行共享必须分别讨论，不能只保护对象析构。
- pipeline 逻辑关系与 BSP 实际连接必须保持一致；操作失败不能提前删除唯一的管理记录。
- prepare 不送帧是实际行为要求，不能只改函数名或日志。底层可能在初始化、绑定时自动使能，需要在 adaptor/BSP 解决。
- 首次启动、停止后重启、仅 prepare 后 release、部分失败后清理均是独立验证场景。
- 已有上板通过的预览不代表后续生命周期或共享改造也已验证。文档必须说明验证覆盖范围。

## 8. 快速接手指南

1. 阅读本文件及全局规则，再查看 `git status`，明确用户现有改动。
2. 阅读 `app/camera/camera.cpp`，了解四阶段调用和实际链路。
3. 阅读 `hal/hal_pipeline.h`、`hal_pipeline.cpp`，确认当前登记、启停、清理及失败保留规则。
4. 涉及平台时阅读 `hal_adaptor/sigma/` 对应节点和 `bsp/308g/` 的封装，必要时只读参考原有 sv_element。
5. 将本次需求与第 5 节的待确认项对照，先与用户敲定相关部分；不得假定共享管理已经实现。
6. 修改后进行适当静态检查，由用户在 Docker 编译并上板验证；不执行 git 提交操作。

## 9. 本次文档记录的验证范围

本文最初仅建立项目规则和 agent 阅读入口，随后经用户确认开始实现共享资源管理。当前资源管理代码及测试已写入，仍仅做静态检查，未编译、未执行测试、未上板；按功能运行控制及 camera 预览接入已写入，尚未增加录像业务；不能把共享预览/录像描述为已经验证可用。


## 10. 录像接口阶段（2026-12-07）

### 10.1 已确认的业务要求

- camera 提供 `prepareRecording(const recording_config&)`、`startRecording()`、`stopRecording()`、`releaseRecording()`；与预览共用 pipeline，不依赖预览先存在。
- 首版 app 选择 H.264、3840×2160、30/1 fps、CBR、20000000 bit/s、GOP 30 帧，保存裸码流，不引入 MP4 或音频。HAL 格式定义 H.264、H.265、MJPEG，不把 app 的选择固化为平台唯一能力。
- 目标公共 Sensor 模式为 3840×2160、30fps，预览拉伸暂不处理。公共源配置不能在另一个功能运行时擅自修改；本轮尚未切换现有 308G 模式。
- prepare 准备资源不出流；每次 start 由 app 选择目录并生成 `record_年月日_时分秒.h264`，目录 `/sdcard` 存在时用它，不存在时用 `/tmp`。目录存在但创建文件失败时返回错误，不自动切换目录；后缀按 app 选择的编码格式生成，不据后缀推断编码配置。
- stop 先停止录像 VENC 并等待正在执行的码流交付回调结束，再由文件节点写完已接受的数据并关闭本次文件；保留资源允许再次 start 新文件。此处不默认承诺取尽硬件内部剩余码流；release 释放录像申请并保护其他功能的资源。

### 10.2 当前落地范围

- `hal/hal_venc.h`：定义 video_codec、rate_control_mode、venc_config 和 hal_venc::set_config；CBR 为目前已约定的码率模式，未来按需求扩展。码率单位 bit/s，帧率为有理数，GOP 对 MJPEG 不适用。参数结构默认未指定；hal_venc 构造提供首版默认值，adaptor 可传入平台默认值，app 可查询后修改。
- `hal/hal_bitstream_sink.h`：独立裸码流文件抽象，提供 set_path；start 创建文件，stop 收尾关闭。端口数量由具体实现提供，不复用原始图像文件节点。
- `app/camera/recording_config.h`：以 encoder 成员组合 HAL 编码配置，提供本次已确认的 app 默认值。
- `app/camera/camera.h/.cpp`：录像四阶段入口均明确返回 CONTROL_UNSUPPORTED；没有实际申请、文件命名、目录检查或录制状态，不得将接口存在描述为录像功能已实现。
- `hal/hardware_type.h`：沿用已有 HW_TYPE_VENC，末尾新增 HW_TYPE_BITSTREAM_SINK，保留既有枚举值；各平台工厂暂未实现创建分支。
- 本轮不新增 adaptor/BSP、不修改 main 或实际预览链路、不扩展 Sensor/SCL 配置接口、不改变并发保护边界。以后落地链路时再兼顾配置、回退及共享运行。
- 后续需明确文件重名策略，以及编码器停止如何确保剩余数据送达文件消费者；本轮不擅自实现覆盖或追加策略。
- 本轮仅接口、配置和明确失败的入口；按仓库规则未编译、未运行测试、未上板。静态检查不能证明编码格式或 4K 模式受平台支持。

### 10.3 编码默认值与当前配置（补充确认）

- `hal_venc` 持有私有 `venc_config m_config`，创建后记录默认配置；`get_config(venc_config&) const` 返回副本。set_config 成功后返回已接受的当前配置，失败不能覆盖之前的值。
- 基类首版构造默认值为 H.264、3840×2160、30/1、CBR、20000000 bit/s、GOP 30；adaptor 可在构造时传入 BSP 默认配置，不要求所有平台固定同一组参数。默认存在不代表实际硬件支持，仍须验证。
- 具体 set_config 实现通过受保护的 update_config 保存成功接受的配置。配置缓存互斥锁只保护读取和更新，不代替平台配置与生命周期同步。
- 本轮仅补充默认配置及查询机制，尚无实际 VENC adaptor，也未修改 prepareRecording 的未实现状态；未编译或执行测试。


## 11. Sensor 模式接口（2026-12-07）

- HAL 新增 sensor_mode，描述 width、height、fps_num、fps_den；帧率使用有理数，实际支持项应是完整宽高与帧率组合，不允许拆开列表后任意组合。
- hal_sensor 要求 get_supported_modes、set_mode、get_mode。创建后、init 前即可查询支持列表及默认选定规格；适配器负责底层查询需要的准备工作。成功查询替换输出，失败不修改输出。
- set_mode 首版仅 init 前允许，精确选择支持项，失败不改变原选择。宽高及帧率分子分母须非零；无效参数、不支持规格、状态不允许分别反馈 INVALID_ARGUMENT、UNSUPPORTED、INVALID_STATE。有理数帧率按数值判断。
- 如何选择最接近业务目标的模式由 app 决定，HAL 不自动降级。get_mode 表示选定模式；初始化后的实际输出通过 port 的媒体信息查询。
- 平台模式编号不暴露给 app；同一宽高帧率对应多个位深/HDR 变体时，首版由 adaptor 提供默认变体，后续再按需求扩展。
- 当前仅新增纯虚契约；test_sensor 和 sigma_308_sensor 显式提供返回 CONTROL_UNSUPPORTED 的实现，保持具体类可创建，不假报平台已具备枚举或切换能力。现有 308G 模式和预览行为未改变。
- 未新增 BSP 能力、app 最近匹配算法或直接节点并发保护；后续 adaptor 实现时须检查模式查询与生命周期的同步。未编译、未执行测试、未上板。


### 11.1 app 模式选择接入

- camera 公共源目标采用 3840×2160、30/1。新建回调中执行查询、选择和 set_mode，再由 pipeline 执行 init；复用节点后仅查询当前模式并检查，不重新设置。
- app/camera/sensor_mode_selection.h 提供选择策略：过滤宽高或帧率不足及无效项；再按宽高比例绝对误差、像素数、帧率从小到大选择，并列保留首项。不交换宽高、不自动降级；帧率使用 64 位交叉乘积比较。
- createCameraSensor、acquireCameraSensor 使用具名函数，失败返回准备错误并由现有 prepare_feature 回退。factory 回调只能返回指针，模式创建错误当前打印原始状态后返回空指针，pipeline 返回 CONTROL_UNSUPPORTED。
- 当前平台模式接口仍未实现，因此 camera 的严格模式选择会使现有 test/308G 准备返回不支持，直到补齐 adaptor。没有回退到旧固定模式，也未修改底层硬件。
- tests/camera_lifecycle_test.cpp 增加可选择模式的 Sensor 替身、初始化前选择检查，以及模式排序和禁止降级的案例；未编译或执行。


## 12. SCL 裁切、缩放与能力查询（2026-12-07）

- 首版增加 get_output_capabilities、get_output_config、set_output_config，按逻辑输出口区分。capabilities 是输出参数，类型为 scl_output_capabilities，不是输入配置。
- 能力字段包含输出宽高最小/最大值、宽高倍数对齐、是否支持裁切、是否每口独立裁切；范围不代表其中任意组合都受支持，具体输入、缩放倍率和裁切限制仍须设置接口校验。
- scl_output_config 使用明确的 use_full_input 标记表示全图，否则 crop_rect 为输入坐标系中的裁切区域。先裁切、再缩放，width/height 表示最终输出尺寸；不把像素格式和输出帧率一并引入本轮接口。
- 首版保证上游已连接、SCL 已初始化且未运行时可查询，平台可允许更早查询；设置还要求对应输出口未绑定下游。失败不修改查询输出或原配置，不能静默调整请求；成功后输出 port 媒体信息须同步。
- 多口共享裁切的平台须报告 independent_crop=false，不能为了配置一口擅自改变其他已连接口。裁切对齐及其他细化能力后续按平台接入需求扩展，不伪造统一限制。
- 当前仅 HAL 契约：test_scl 和 sigma_308_scl 显式返回 CONTROL_UNSUPPORTED，保持已有实例可创建，未改变 BSP、当前固定输出或 app 链路。没有增加参数缓存或节点能力并发保证。
- 本轮修改 hal/hal_scl.h、hal_adaptor/test/test_scl.h、hal_adaptor/sigma/sigma_308_scl.h 及本文；未编译、未执行测试、未上板。


## 13. camera 录像编排初步实现（2026-12-07）

- 已确认分支：同一 SCL 逻辑口 0 保留预览 170×304，逻辑口 1 用于录像 3840×2160，adaptor 映射物理口；不支持时反馈错误，不修改预览尺寸，不改为独立 SCL。
- camera::prepareRecording 按 recording 功能申请 sensor、isp、scl、recording_venc、recording_file；共享前三级及两条上游连接，录像独占编码和文件节点。Sensor 沿用公共 4K/30 选择策略；输出口 1 查询能力、当前配置，设置全图缩放并核对实际媒体宽高和帧率，VENC 在 init 前设置参数。
- acquireCameraNode 从 acquirePreviewNode 改名，供预览和录像共用。ensurePipeline 统一公共 pipeline 创建；prepareRecordingResources、configureRecordingOutput、createRecordingEncoder、buildRecordingPath 承担固定步骤，lambda 仅转发。
- 录像 config 显式指定编码参数，当前公共源策略限制不超过 3840×2160、30fps，不偷偷重配共享 Sensor。重复相同 prepare 幂等，不同参数要求先 release；平台仍决定具体格式/码率组合是否支持。
- startRecording 按实际编码格式选择 .h264/.h265/.mjpg，并生成 record_YYYYMMDD_HHMMSS；/sdcard 存在且为目录时使用，否则使用 /tmp；查询出现非 ENOENT 错误时明确反馈失败。已有同名路径时返回错误；HAL sink start 还须排他创建，避免检查后的竞争覆盖，不追加旧文件。
- stopRecording 仅撤回录像运行申请；releaseRecording 停止后撤回资源，不再因为预览仍运行而整体返回 WOULD_BLOCK。具体拆链/配置恢复失败仍保留记录供重试。start/stop 失败标记 m_recording_failed，成功 release 后才可重新 prepare。
- camera.stop 现在停止预览和录像，deinit 先停止所有功能，再分别 release，避免另一个功能运行导致无法整体退出；init/start 仍沿用预览入口；main 的后续测试接入见下节。
- prepare 的资源/连接由 pipeline 自动反向回退。最初未包含 SCL 口 1 配置恢复；2026-12-08 已通过 resource_request::configure 接入逆序恢复，见第 15 节。
- 当前未实现平台 Sensor/SCL 接口、VENC 与 bitstream sink adaptor，真实准备仍可能返回不支持；停止回调同步、文件队列收尾、重新启动的关键帧和文件排他创建须由后续平台实现保证，不能因 app 调用正确就宣布已完成。硬件内部剩余码流能否取尽，须另行核实 SDK 并验证，不能把文件队列排空视为硬件编码排空。
- tests/camera_lifecycle_test.cpp 增加软件 SCL/VENC/码流文件替身，覆盖录像独立于预览、双功能共享、消费者先启、重启、编码及文件失败回退/重试、H265/MJPEG 后缀等；仅定义测试，未编译/执行/上板。路径测试使用当前系统目录及时间，替身不实际写录像文件；仅检查路径格式和打开/关闭状态，不能验证排他创建、同秒重名及真实写入，重启案例也不证明产生了新的实际文件。


### 13.1 main 预览与录像测试入口

- main 使用 app 默认 recording_config，当前仍顺序调用 preparePreview、prepareRecording、startPreview、startRecording；该测试顺序不是要求 app 必须停流准备的接口约束。
- 每一步检查退出信号和返回值，失败不继续后续准备或启动；任何部分失败也执行 camera.stop 和 camera.deinit，分别检查，避免跳过清理。
- 两项启动成功后持续运行至 SIGINT/Ctrl+C 或 SIGTERM；命名、目录选择、链路和编码配置留在 camera。handler 只置位，清理在主线程执行。
- 本轮仅修改 app/main.cpp 与规则记录，未实现平台能力；当前 adaptor 仍可能在准备阶段返回不支持。未编译、未执行测试、未上板。

### 13.2 录像停止与失败恢复：已确认设计

- 停止顺序由 HAL pipeline 管理，继续使用按功能运行申请和上游先停规则。VENC stop 成功后不得再交付码流，且正在执行的交付回调必须已结束；文件节点随后关闭接收入口、处理已接受数据并关闭文件。共享 sensor、ISP、SCL 若仍有预览运行申请，不随录像停止。
- 码流文件节点可以同步写入或内部排队，app/HAL 不参与逐包搬运。写入或关闭失败必须反馈；停止/清理未成功时保留必要状态，供调用方重试，不能假报成功或继续启动新录像。
- 可参考 sv_element 的 VENC 取流互斥和 SEE0115 的文件队列收尾实现，但不直接照搬 sv_graph 链式 stop：当前 sv_graph::for_all 是下游优先，和本项目停止顺序不同。不修改原有 sv_element 或 sv_stream_demo。
- sv_venc::stop 当前调用 StopRecvPic、注销取流事件、关闭 FD，没有显式取尽硬件码流的循环。因此首版不承诺所有已送入硬件的图像都会落盘；是否支持取尽剩余码流及其完成条件，由后续 adaptor 基于 SDK 核实，不能用固定 sleep 假装完成。
- prepare 中修改配置前必须取得原配置快照，只恢复本次实际修改的配置。失败撤回顺序须与操作依赖相反：先解除新增的下游连接，再恢复 SCL 输出口原配置，最后撤回对 SCL 及上游资源的申请；不得影响预览口 0 或其他功能持有的配置。
- 配置恢复须纳入可重试的清理记录，而不是只靠局部对象析构或打印日志。恢复失败时保留原配置快照、目标节点及未完成步骤，禁止将该次准备视为干净失败后直接重新 prepare/start；显式清理成功后才允许重试。准备原始错误和清理错误分别记录，不能由后一个错误覆盖前一个错误。
- 本节确认时仅有停止契约，SCL 配置恢复尚未实现；2026-12-08 已接入配置恢复动作及失败重试记录，见第 15 节。停止回调同步和文件排空仍待实际 adaptor 实现，不能描述成已验证。

### 13.3 后续验证范围：已确认设计

- 软件节点验证：VENC 的交付回调未结束时 stop 不得返回；文件 stop 在 VENC stop 成功之后执行，且等待已接受队列处理完成。VENC 停止失败时文件消费者保留，允许继续接收尚未结束的数据并重试停止。
- 配置失败注入：SCL 设置失败保持原值；设置成功后媒体信息查询、VENC 创建/init、文件创建/init、绑定等任一后续步骤失败，检查仅撤回录像的资源/连接并恢复原配置。再注入断连或配置恢复失败，检查清理记录保留、预览不被误停及后续清理可重试。
- 文件验证：排他创建、不覆盖同名文件；写入或关闭失败明确返回错误；正常停止后文件不再被访问；停止后重启生成可独立解码的新录像，不能仅验证 start 返回成功。
- Docker 编译后上板分别验证录像独立运行、与预览共存、重复启停、信号退出、失败后重试；检查真实 H.264 文件的可解码性、首帧和末尾完整性。硬件尾部是否丢帧须另用帧数/时间戳与 SDK 行为核对，普通可播放不等于证明硬件已排空。
- 本轮未编译、未运行测试、未上板；以上为后续验收要求。

## 14. 308G Sensor 模式适配（2026-12-08）

- 当前新增 `bsp/308g/sensor_modes.h/.cpp`，复用 sv_sys 初始化系统环境，直接调用 MI_SNR_QueryResCount/GetRes 查询 Sensor 0 模式，不调用 sv_sensor::get_sensor，不设置模式、帧率或 Enable，不创建 VIF。SDK 查询是否在当前固件上支持启用前执行，仍须上板确认；失败明确返回错误，不退回伪造列表。
- BSP 模式记录保留 SDK 编号、有效裁切宽高和整数帧率，不依赖 HAL。尺寸与 sv_vif 的 stCropRect 语义一致，不采用可能包含额外区域的 stOutputSize。
- 首版每个 SDK 模式枚举其最高帧率，以及 min/max 范围包含的 30fps（与最高值相同则不重复）；不宣称穷举范围内所有帧率。set_mode 只接受枚举出的完整组合，不根据 min/max 擅自接受任意帧率。
- sigma_308_sensor 实现 get_supported_modes/set_mode/get_mode：HAL 列表按完整规格去重，同规格变体按 SDK 顺序取首项，模式编号不暴露给 app。有理数帧率按数值比较，接受 60/2 等与 30/1 等值的输入，保存为整数/1；不支持组合和查询失败不改变原选择或调用方输出。
- 默认保留原模式 4、30fps；如 SDK 未报告此组合，get_mode/init 返回不支持，不偷偷换档。app 可以先查询列表并 set_mode，init 再将选定编号传入 sv_vif::get_instance，设置帧率并核对 VIF 的模式编号、输出尺寸和帧率记录。该核对是平台元数据检查，不是实测帧率。
- set_mode 只允许 init 前（成功 deinit 后亦可），不在已创建 VIF 上动态换档。deinit 保留选定配置，后续 init 可重用。Sensor 实例状态、模式选择和生命周期由实例 mutex 串行保护，不表示其他节点、SDK 全局单例或跨实例访问已全部线程安全；仍禁止与 sv_stream_demo 同时占用硬件。
- 本轮只实现 Sensor 阶段，未实现 SCL 新接口、VENC/码流文件 adaptor 或配置事务恢复。现有 main 仍可能在后续 SCL 查询阶段返回不支持，不可宣称录像已经打通。
- 构建脚本递归收集 bsp/308g 的 cpp，本轮无需新增 SDK 库或修改原有 sv_element。未编译、未运行测试、未上板；仅做静态检查。
- 下一步 Docker/板端验证：init 前查询列表及默认值；选择真实 4K/30（以及等值有理数帧率）；不支持和无效参数失败后原选择不变；init 后拒绝 set_mode；输出媒体信息与选择一致；deinit 后重新选择、初始化；查询失败不覆盖输出。不要求本轮已缺失的 SCL 能力成功。


## 15. 308G SCL 双输出与配置恢复（2026-12-08）

- sigma_308_scl 实现 get_output_capabilities/get_output_config/set_output_config，三个逻辑口对应 HWSCL0/1/2。参照 sv_scl 的 308G 平台规格，口 0/1 上限 3840×2160，口 2 上限 1920×1080；本适配保守提供最小 16×16、NV12 偶数对齐。范围不是任意缩放组合均可用的保证，真实硬件组合和带宽仍需板端验证。
- 每个输出口独立使用 sv_port_out 裁切和媒体尺寸，不修改公共输入裁切。裁切坐标与宽高须偶数、至少 16×16、不越输入有效边界；全图使用零裁切缓存。允许运行中配置空闲输出口；禁止修改已连接/持有 pull 的输出口，不静默修正参数。
- BSP 新增 scl_output.h/.cpp，负责将未连接输出口的媒体尺寸和裁切交给 sv_element。与现有 sv_scl 行为一致，此阶段保存端口配置，绑定使能时才真正应用硬件参数；不能把 get_output_config 返回的值当作实测输出。绑定/使能失败须反馈，旧 sv_element 的错误透传限制仍存在。
- init 为三个输出口设置可查询的初始尺寸（当前均为 170×304），不创建 pull、不产生帧。app 后续将口 1 改为录像大小，口 0 不变；get_output_media_info、connect/disconnect 扩展到三个口，deinit 检查所有口已解绑。隐藏 pull 仍按输出口复用，创建时改用该口配置尺寸，不再一律使用预览大小。
- HAL 新增 resource_request::configure(apply, restore)，不是平台配置接口，而是通用操作记录：先登记恢复回调，再执行配置；prepare 失败或正常 release 都按申请逆序执行 restore。回调在状态锁外执行、仍持有 pipeline 控制权，遵循 request 原有线程/作用域限制。配置独占与兼容性由 app 负责，不提供通用配置共享计数。
- camera 在修改录像 SCL 口 1 前保存原配置，具名 applyRecordingOutput/validateRecordingOutput/restoreRecordingOutput 负责设置、媒体信息检查和恢复；lambda 仅转发。恢复动作位于 SCL 申请之后、VENC/文件申请和连接之前，清理时后续连接和节点先撤回、配置再恢复，最后才撤回 SCL 及上游引用。
- 恢复失败保留回调及配置快照、SCL 引用和剩余清理记录，feature_cleanup_status 记录清理错误，prepare 返回原始错误；不允许直接 prepare/start，release_feature 可重试。callback 捕获的节点 shared_ptr 不等于新的业务引用。正常 release 也恢复原配置；本策略要求配置口由该功能独占，不得擅自修改其他功能依赖的口。
- tests/pipeline_resource_test.cpp 增加下游先断开、配置恢复失败保留引用、阻止启动、清理重试、准备原始错误不被覆盖以及 apply 部分失败仍恢复的场景；tests/camera_lifecycle_test.cpp 增加编码器 init 失败后共享 SCL 配置恢复检查。测试代码已写入，按规则未编译、未执行。
- 本轮未实现 VENC/码流文件 adaptor；main 到达创建 VENC 时仍应返回不支持并撤回本次准备。尚未编译/上板；Docker 编译后需验证双口尺寸、各口裁切隔离、恢复重试、口 0 显示保持不变和停止后重新准备。静态检查不证明 4K 录像带宽或 sv_element 硬件错误传播符合要求。


## 16. 308G VENC 适配（2026-12-08）

- 新增 hal_adaptor/sigma/sigma_308_venc.h/.cpp 并接入 HW_TYPE_VENC 工厂分支。set_config 在 init 前校验并保存配置；init 创建 BSP 编码对象和设备引用，实际编码通道沿用 sv_venc 在上游绑定时创建，不因 init 或 bind 启动取码流。
- 首版接受 H.264/H.265/MJPEG、CBR、16×16 至 3840×2160 的偶数尺寸、最高 30fps 的整数帧率；等值有理数如 60/2 可接受，30000/1001 不被舍入。码率须非零且不超过 int 正数范围，H.264/H.265 GOP 非零且可由 int 表示；硬件具体组合仍由创建通道、绑定与 SDK 查询确认，不承诺范围内每组均可用。
- BSP 新增 bsp/308g/venc.h/.cpp，venc_settings 不依赖 HAL。内部 controlled_venc 模板分别派生 sv_venc_h264、sv_venc_h265、sv_venc_jpeg，复用通道创建、编码属性、内存池和 read_frame_inner 的 GetStream/ReleaseStream，不修改原有 sv_element。H.264 使用 profile 2，H.265 使用 profile 0，无 B 帧，普通参考模式。
- 原 sv_venc 的码率构造参数最终乘以 1024；直接整除会将 20000000 bit/s 改成 19999744。BSP 重写 fill_chn_info，仅覆盖 SDK CBR 码率字段为精确 bit/s；绑定后 GetChnAttr 核对尺寸、CBR、码率、帧率和有效 GOP，不将参数缓存当作已生效。
- VENC 输入只声明硬件 FRAME_BASE 能力，SCL 口 1 直接硬件绑定，不创建图像 pull。输入为 NV12，宽高必须等于编码配置，上游帧率不得低于编码目标；输入口设置目标帧率供 sv_element 绑定帧率控制。编码输出经 sv_element 软件回调直接交给支持 software_callback 的下游，app 不逐包取流。
- 已确认优先复用 sv_element 已有实现，不为适配 HAL 重写已有正常启停及取流流程。此前自建 select、重复调用 StartRecvPic/StopRecvPic 的实现已撤除；不修改原有 sv_element。
- BSP 的 venc_runtime 与 sv_venc 是同一实例的两个接口；adaptor 的 start_with/stop_with 调用本节点有返回值的入口，内部直接复用 Encoder::start()/stop()，不走丢失返回值的 graph 控制器，不维护第二份拓扑。H.264/H.265 成功启动后调用原 request_idr；该接口无返回值，失败沿用原日志，不声称首帧 IDR 已确认。
- 原 stop 通过 m_mutex_fd 与 read_frame 串行，成功后停止下游交付；StopRecvPic 失败则返回错误并保留启动标志，pipeline 不继续停止文件消费者。原 selector 线程常驻对象内，stop 不 join，不保证硬件剩余码流取尽。禁止从自身交付回调线程调用 stop。
- 原 start 在 StartRecvPic 失败前已取得 FD、尚未创建 selector，直接调用原 stop 可能解引用空 selector。BSP 只在此失败分支直接检查 CloseFd 并复位 FD，失败保留供重试；正常路径的 GetFd、收流启停、FD 注销/关闭均由原 sv_venc 执行。该分支依据 SDK 失败返回未成功使能接收的语义，仍须板端故障验证。原 start 成功但 FD 为负时，本地返回错误，随后使用已建立 selector 的原 stop 清理。
- release_channel 复用原 destroy_chn；adaptor deinit 要求节点停止、两端解绑，随后 reset BSP。原 stop 不检查 CloseFd，原 destroy_chn 不检查 DestroyChn，因此不能承诺这两个 SDK 错误被 HAL 捕获或可重试。基类 CreateChn 后续步骤失败时仍通过 GetChnAttr 识别已创建通道并保留到 deinit。
- 复用原生命周期也保留其边界：single_select 可在 remove_fd 前复制回调，原 sv_venc 析构体先清理端口/包缓冲，selector 的成员析构随后才 join；因此停止交付不等于已证明对象销毁无并发风险。当前不新增线程管理或修改原库，此风险须单独验证及讨论，不能将本次改造描述为完全解决析构同步。
- 取流复用 sv_venc 的编码包拷贝和池管理，没有新增像素帧复制或无界软件队列；其已有内存分配失败、GetStream/ReleaseStream 错误行为仍须后续审查/验证。现有原始图像 frame_sink 没有改变，裸码流 bitstream_sink 工厂分支本阶段尚未实现。
- 本轮按规则未编译、未运行测试、未上板，仅静态检查。后续 Docker 编译须检查 SDK 类型/模板继承兼容性；板端核对精确 20Mbps 属性、双口帧率/尺寸、首帧 IDR、重复启停、SDK 启停失败、失败启动 FD 清理、下游回调停止及对象析构时序；关闭/销毁的底层错误需查看原日志，不能假设 HAL 已捕获。码流文件节点未完成前，main 仍会在申请文件节点时失败并回退，不代表录像已打通。


## 17. 运行期间增删功能分支（2026-12-08）

- 用户确认 app 可在运行期间请求调整 pipeline。此前将 308G 的运行时绑定限制扩大成 HAL 整体 prepare/release 限制，现予以替代；控制互斥、拓扑合法性、节点/连接/运行申请计数、失败回退仍保留。
- prepare 仍不启动新功能或向新功能交付业务数据。已有公共源可保持出流，adaptor 必须保证新消费者未 start 时不会进入实际业务处理；不支持该语义的具体绑定不能假装成功。共享 Sensor 模式、公共裁切等配置不得因新功能被擅自修改。SCL 空闲输出口的尺寸缓存与公共输入配置分开处理。
- HAL 删除 has_feature_runners 整体限制；release_feature_inner 只要求本功能运行申请已撤回，最后一个节点申请还须检查该节点没有运行申请。绑定不支持、资源不足、配置冲突等仍按操作返回错误，prepare 撤回本次成功步骤；回退失败保留记录并反馈，不中止已经运行的预览。
- 308G SCL 通过原 sv_scl 按输出口使能及硬件绑定复用现有实现，不修改 sv_element。动态硬件分支预期路径为：预览运行 → 配置空闲口 1 → 创建未启动 VENC → 绑定 → start 码流消费者和 VENC；停止时先停止 VENC 与消费者，再解绑口 1、销毁专属节点、恢复口 1 缓存。共享 SCL 及口 0 pull 保持运行。
- BSP configure_scl_output 仅配置未连接且未使能的输出口；已连接或已使能时返回失败，不修改尺寸、裁切和对齐缓存。2026-12-10 修订：原先调用受保护的 sv_port_out::enable_port(false) 无法编译，现取消自动关闭端口的行为，不修改原 sv_element。绑定失败若留下已使能端口，必须先完成资源清理；本函数不提供自动恢复，配置恢复失败仍保留清理记录。原 sv_element 部分 SDK 错误不透传的边界仍存在，不能承诺所有硬件失败均已被捕获。
- tests/pipeline_resource_test.cpp 覆盖运行中复用申请、释放共享申请、新增分支、平台拒绝绑定、准备失败回退、启动失败、拆链失败保留记录和重试；tests/camera_lifecycle_test.cpp 改为先启动预览再准备录像，并检查准备、启动、停止、释放与准备失败不误停公共节点。
- 本次只完成上述代码与静态检查；未编译、未执行测试、未上板。308G 裸码流文件 adaptor 尚未实现，不能声称真实动态录像已打通。后续 Docker/板端须验证口 1 的动态使能/解绑是否影响口 0、VENC 在 start 前不交付码流、stop 后不再回调、失败恢复与重复操作。软件分支动态增删仍待后续设计，不在本次硬件分支支持范围内。


## 18. 308G 应用源码依赖隔离（2026-12-09）

- 以本地 bsp/308g/isp_tuning.h/.cpp 替代对 sv_isp_pocket 的继承依赖；isp_tuning 直接继承公共 sv::sv_isp，preview_isp 继承本地 isp_tuning，该次迁移保留当时的延迟绑定、IQ 线程及启停行为；输入绑定职责已由第 19 节的新方案替代。
- 校准服务在 bsp/308g/calibration 中本地维护，类型为 bsp_308g::calibrate_service；校准参数、Golden 数据及辅助算法从已确认版本复制。校准接口使用公共 sv_element 的 sv_calibrate_iface.h，不复制另一份同名接口。
- ImageUtils/MathUtils 与 RGB 转换代码分别位于 bsp/308g/image_utils 和 rgb_utils；移除六个转发包含外部 cpp 的编译入口。hal_demo2.mk 移除所有 sv_stream_demo 包含路径，由既有递归源码/头文件目录收集本地文件。
- 本轮仅进行复制、类名/命名空间和构建引用调整，保持原算法及板端资源路径，不新增业务能力。复制文件记录原文件及来源提交、作者，不继续自动跟随另一应用的代码变更。
- 未编译、未上板。静态检查应确认本地源码不再包含 sv_stream_demo 文件、所有本地引用可解析、复制实现除名称/命名空间/空白调整外与来源一致；Docker 编译及 IQ/校准/预览回归仍须执行。


## 19. 308G Sensor → ISP 逻辑连接与实际绑定分离（2026-12-10）

- 已确认方向：HAL/adaptor 的逻辑连接不要求立即建立底层硬件绑定。308G 的 Sensor → ISP 在 prepare 阶段仅登记连接和输入规格，由 sigma_308_sensor 的 start/start_with 调用原 sv_vif::connect_next 建立实际绑定。不能为实现 prepare/start 分离而让 ISP 直接操作 VIF 输出。
- 当前实现：Sensor 保存下游节点标识与 BSP 输入端点，ISP 通过平台私有 prepare_input/release_input 保存弱上游引用。prepare_input 不调用底层 connect、不伪造 sv_port_in::m_connect_port；提供固定 180 度、无裁切情况下的 ISP 输出尺寸和帧率缓存，供 SCL 准备使用。此缓存是准备配置，不是已出流或硬件生效的证明。
- preview_isp 不再重写输入 connect_up/disconnect_up，不再调用 MI_VIF_EnableOutputPort，也不维护 VIF 恢复标志。真实绑定复用公共 sv_element，ISP 仍维护自身 IQ 线程；ISP start 允许输入尚未实际绑定，不能同步等待出帧而阻塞随后启动 Sensor。
- 首次 start 由 sv connect 完成输出属性配置和绑定，再执行原 VIF start；重复 start 不重复绑定。stop 复用原 VIF stop 关闭输出，保留底层绑定和逻辑登记；下一次 start 由 VIF 自己恢复输出。release 在节点停止、IQ 线程退出后拆除实际绑定并清除登记。
- start 绑定失败时关闭 VIF，已成功的绑定作为已申请资源保留，直到失败后的 release 清理；这不是立即撤销所有硬件绑定的承诺。HAL 原有 runtime_failed 规则要求 release 后重新 prepare。原 sv_graph 不返回 VIF 启停结果、原 sv_port_in 拆链不透传 MI 解绑失败的限制仍存在，不宣称底层错误已全部捕获。
- 当前只延迟 Sensor → ISP 这一条源头连接；ISP → SCL、SCL 下游仍可在 prepare 中建立底层连接，源头未接通时不向它们交付 Sensor 图像。共享节点/边引用与运行引用仍由 HAL 管理，复用同一逻辑边不会重复调用平台登记。运行中新增 Sensor 下游尚不支持，不扩大本轮范围。
- 不修改 HAL 通用接口、原 sv_element 或其他应用。不新增帧拷贝、像素队列或 pull。尚未编译、未执行测试、未上板；须由 Docker/板端检查 prepare 不出流、首次 start、stop/start、未 start 即 release、prepare/start 失败清理及预览/录像共享引用。

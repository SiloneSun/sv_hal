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
- 预览、录像和UVC媒体准备的节点组织已按第31.5、31.7、31.8节迁入pipeline需求实现；camera负责原业务协调和状态结果。旧acquireCameraNode等准备入口已删除；动态重配编排按31.9迁入pipeline；service/App组装拆分进度及验证边界以31.11为准。

### 1.2 HAL 内部并发保护

- 已确认原则：HAL 自身负责内部状态与控制时序的同步，不能假定 app 会替 HAL 加锁。但加锁不替代状态检查，也不保证任意调用顺序都能成功。
- 当前实现范围是 `hal::pipeline`：控制入口互斥，同一时刻的竞争调用或回调重入返回 `CONTROL_WOULD_BLOCK`，不排队等待前一控制操作完成。调用方按业务决定重试，不能将忙误认为操作已完成。
- 节点表、拓扑、资源申请及运行申请记录由状态 mutex 保护，查询返回调用当时的状态快照；查询结果不保证节点之后一直初始化或运行。
- 调用资源准备回调、factory、adaptor/BSP 启停/绑定/反初始化及节点析构时释放状态锁，但保留控制权，避免底层线程查询 pipeline 与 stop/join 相互等待。内部辅助函数不再次获取控制权。
- `resource_request` 只能在本次同步准备回调的线程和作用域内使用，不得保存后异步使用，也不得在创建回调中嵌套申请。节点归属采用原子操作，禁止同一节点同时登记到两个 pipeline。
- 对象生命周期仍由调用方保证：销毁 pipeline 前应结束外部并发访问。析构仅尽力清理；底层清理失败不代表硬件已被成功释放，应优先显式 release/clear 并处理错误。
- 尚未覆盖：直接调用 node 虚函数生命周期、media info、customer_process 及具体 adaptor 能力的并发安全，不能因为 pipeline 已加锁就声称整个 HAL 已线程安全。camera 属于 app，其自身业务状态仍要求调用方串行控制。
- 新增 `tests/pipeline_concurrency_test.cpp` 覆盖控制竞争、查询、回调重入、stop 等待查询线程、request 线程限制及析构查询；按仓库规则尚未编译或执行。

### 1.3 避免魔数

- 对有业务含义、平台含义或可能调整的数字，使用语义明确的具名常量、枚举或配置项，不在调用点散落裸数字。命名应说明用途，不能只是将数字换成无含义的名称。
- 同一个含义的值集中定义；配置、查询、绑定、解绑及校验应引用同一个定义，避免修改时逐处查找。数值相同但含义不同的参数，不应为了复用数字而共用常量。
- 常量放在合适的职责层和最小可见范围：app 的逻辑端口分配属于 app，平台物理端口映射及硬件限制属于 adaptor/BSP，不因消除魔数而将平台细节上移到 HAL。
- 普通计数初值、明确的零值检查等不机械地替换为常量；历史魔数随对应模块修改逐步整理，不借此扩大单次改动范围。
- camera 当前在 camera.cpp 内集中定义 kPreviewSclOutputPort、kRecordingSclOutputPort，分别用于预览与录像的 SCL 输出配置、媒体查询及连接。后续调整逻辑输出口时，修改对应常量即可；所选端口仍须满足平台能力和占用条件。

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

- 相机预览/录像/ISP业务封装在 `sx_app::camera_service`；App独立组装UVC服务和视频协调模块，main负责入口与信号处理，不堆积节点编排细节。当前拆分及验收范围见31.11。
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
- BSP 模式记录保留 SDK 编号、输出宽高和整数帧率，不依赖 HAL。2026-12-11 修正：模式宽高取 stOutputSize；stCropRect 描述 ROI，不作为 Sensor 输出尺寸。原先使用裁切宽高会将 4096×3072 和 3840×2160 两个档位错误合并。App 现有完整遍历策略不变，目标 3840×2160@30 应匹配该输出规格。初始化分别核对 Sensor 输出尺寸与原 sv_vif 使用 ROI 尺寸的端口记录，不混为同一规格，也不修改原库。输出 port 查询仍描述该 BSP 端口的媒体信息，与 Sensor 模式列表的语义区分。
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
- 初版 init 曾为三个输出口设置 170×304 初始尺寸；2026-12-12 已取消，见第 20 节。app 分别配置预览口 0、录像口 1；get_output_media_info、connect/disconnect 支持三个口，deinit 检查所有口已解绑。隐藏 pull 仍按输出口复用，创建时使用该口配置尺寸，不再一律使用预览大小。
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
- 当前实现：Sensor 保存下游节点标识与 BSP 输入端点，ISP 通过平台私有 prepare_input/release_input 保存弱上游引用。prepare_input 不调用底层 connect、不伪造 sv_port_in::m_connect_port，只登记输入来源和帧率。2026-12-11 调整：ISP 输出在 connect_next 请求对应口时，由 prepare_output 按该口配置计算尺寸与帧率，不再提前遍历全部输出口。当前ISP不旋转、不裁切（2026-12-18将安装补偿移至预览SCL口）；同一输出口多个下游共享规格，不重复覆盖，独立裁切/缩放尚未实现。未连接输出的 HAL 媒体查询返回无效状态，查询和清理不创建闲置输出口。此缓存是准备配置，不是已出流或硬件生效的证明。
- preview_isp 不再重写输入 connect_up/disconnect_up，不再调用 MI_VIF_EnableOutputPort，也不维护 VIF 恢复标志。真实绑定复用公共 sv_element，ISP 仍维护自身 IQ 线程；ISP start 允许输入尚未实际绑定，不能同步等待出帧而阻塞随后启动 Sensor。
- 首次 start 由 sv connect 完成输出属性配置和绑定，再执行原 VIF start；重复 start 不重复绑定。stop 复用原 VIF stop 关闭输出，保留底层绑定和逻辑登记；下一次 start 由 VIF 自己恢复输出。release 在节点停止、IQ 线程退出后拆除实际绑定并清除登记。
- start 绑定失败时关闭 VIF，已成功的绑定作为已申请资源保留，直到失败后的 release 清理；这不是立即撤销所有硬件绑定的承诺。HAL 原有 runtime_failed 规则要求 release 后重新 prepare。原 sv_graph 不返回 VIF 启停结果、原 sv_port_in 拆链不透传 MI 解绑失败的限制仍存在，不宣称底层错误已全部捕获。
- 当前只延迟 Sensor → ISP 这一条源头连接；ISP → SCL、SCL 下游仍可在 prepare 中建立底层连接，源头未接通时不向它们交付 Sensor 图像。共享节点/边引用与运行引用仍由 HAL 管理，复用同一逻辑边不会重复调用平台登记。运行中新增 Sensor 下游尚不支持，不扩大本轮范围。
- 不修改 HAL 通用接口、原 sv_element 或其他应用。不新增帧拷贝、像素队列或 pull。尚未编译、未执行测试、未上板；须由 Docker/板端检查 prepare 不出流、首次 start、stop/start、未 start 即 release、prepare/start 失败清理及预览/录像共享引用。


## 20. SCL 创建与业务端口配置分离（2026-12-12）

- 工厂只创建无尺寸参数的 sigma_308_scl；构造及 init 不写入预览、录像宽高，不统一配置各口裁切。init 仍准备 NV12 类型、端口深度及既有缓冲对齐属性，不创建 pull。
- 沿用 sv_element 的默认媒体信息继承行为：尚未显式设置宽高的输出口在输入已连接后继承输入尺寸。该默认值是可查询的有效配置，不是已经完成硬件使能的证明，也不保证满足每个输出口的硬件尺寸限制；使用前须按能力显式配置。不新增 HAL 接口或零尺寸清空约定。
- camera::configurePreviewOutput 在预览 prepare 内显式配置口 0：完整输入、170×304。configureRecordingOutput 显式配置口 1：完整输入、录像配置指定的尺寸。端口编号和用途由 app 选择，不由 SCL 工厂决定。
- configureSclOutputPort 负责按口查询能力、保存旧配置，并登记 applySclOutputPortConfig/restoreSclOutputPortConfig。即使目标尺寸与默认相同也显式设置；apply 核对输出媒体尺寸，录像额外核对帧率。裁切仍经 scl_output_config 指定，具体坐标、范围和对齐交由 adaptor 校验。当前预览及录像选择全图，不在本轮新增业务裁切策略。
- 失败回退或正常 release 时，先释放该功能的下游节点和连接，再恢复该口原裁切与尺寸，最后撤回公共上游申请。原先隐式继承的配置按查询到的有效尺寸恢复，不保证恢复为内部“未显式设置”的表示；不因一口配置或恢复而覆盖其他口。底层已使能端口仍受第 17 节限制，恢复失败保留清理记录，不绕过 sv_element 操作硬件。
- tests/camera_lifecycle_test.cpp 改为按口保存配置，覆盖默认尺寸不等于预览尺寸、显式预览配置、双口尺寸隔离、预览准备失败恢复，以及录像失败恢复原有 ROI 和输出尺寸。测试使用软件替身，不能证明真实 SCL 裁切或缩放效果。
- 本轮仅静态检查，未编译、未运行测试、未上板。后续由用户 Docker 编译，检查预览口 0 的 170×304、录像口 1 的独立配置及失败恢复；实际裁切效果另需板端验证。裸码流文件节点和音频/MP4 不在本轮范围，录像准备仍会在缺失的文件节点处失败。


## 21. 多实例、统一身份及旋转显示：分步设计（2026-12-12）

### 21.1 已确认的方向

- 同一模块类型允许创建多个 HAL 逻辑实例，不引入 subnode；一个实例可以组合多个 BSP 对象，但不能默认同类模块必须合并成一个 HAL node。
- 节点统一以类型和逻辑 id 标识，名称由 HAL 普通函数生成；id 不直接代表 SoC dev。创建、查找、登记后续使用同一个身份规则。factory 负责创建，pipeline 负责业务复用。
- 名称生成与平台支持查询分离；查询不预留资源，创建必须重新校验。创建结果须能区分不支持、资源占用及创建失败，节点 init 错误仍在初始化阶段反馈。
- adaptor 可以共享物理资源，但必须保证各逻辑实例的配置与生命周期不相互破坏；不能保证时明确拒绝。优先复用 BSP 已有的 device 生命周期管理，不维护矛盾的重复计数。具体资源分配方案尚未实现。
- 显示端提供旋转状态、当前配置和建议尺寸；camera 通过轮询或通知获知变化，并在其控制流程中协调 SCL、显示端及失败恢复。显示节点不直接修改 SCL，状态回调不直接重配硬件，不影响录像等其他分支。

### 21.2 分步实现与检查点

1. 统一身份基础：定义 node_id、make_node_name 并增加独立测试。本轮已写入代码，仅静态检查，未编译和运行。
2. 工厂接口：增加按类型和 id 的支持查询、带状态的创建结果，迁移各平台工厂并保留旧调用的临时转发；本轮已写入代码，仅静态检查。app/pipeline 的新接口迁移归入下一步；先如实报告现有支持范围，不伪造多硬件实例能力。
3. pipeline/app 接入：创建、查找、登记和连接统一使用上述身份，保留节点、连接、运行申请的管理规则和失败回退。本轮已写入代码，仅静态检查，见第 21.5 节。
4. 308G 多实例：检查 sv_element 的 device/channel 所有权、全局 HWSCL 分配与绑定限制；确定并实现 SCL 实例分配、兼容性校验和局部失败清理。此步需要先对齐实际 dev 映射，不能凭 id 猜测。
5. 旋转显示 HAL：已定义通用显示基类及物理分辨率、建议输入尺寸、旋转状态查询，linux_fb 继承该基类；实际输入尺寸沿用 port media_info。本步先完成查询契约，不加入期望输入尺寸设置，详见第 21.10 节。
6. 308G 显示适配：实现上一步接口，保持图像处理与显示职责边界。
7. camera 协调：先用轮询发现方向变化，在串行控制流程中重配预览端口与显示端，处理停启、失败恢复和重复方向变化；通知方式按需要后续加入。

每一步独立复核、向用户对齐进度后再进入下一步。第 2 至 7 步是任务方向，不代表具体接口及实现细节已全部确定。原计划中的码流文件、音频及 MP4 仍是后续独立任务，本轮不顺带实现。

### 21.3 本轮实现边界

- hal/hal_node_identity.h/.cpp 提供 node_id（uint32_t）和 make_node_name(type, id)，已知类型按固定前缀生成名称；未知或非法类型返回空字符串，不依赖平台。
- tests/node_identity_test.cpp 覆盖不同类型、不同 id、最大 id 及无效类型，并接入 CMake 的独立测试目标。
- 现有 factory、node 对象、pipeline 和 app 尚未迁移；因此新增命名规则暂未用于实际链路，不宣称多实例资源隔离已经实现。
- 按项目规则未编译、未运行测试、未上板，静态检查不等于测试通过。


### 21.4 工厂支持查询和创建结果（第 2 步）

- node_factory::query_node_support(type, id) 为平台实现的只读支持查询，不分配资源、不承诺资源当前可用。create_hal_adaptor(type, id) 为 HAL 统一创建入口，校验类型和支持情况后调用受保护的 create_node(type, id)。未知/非法类型返回 INVALID_ARGUMENT，不支持的组合返回 UNSUPPORTED，不能自动换成 id 0。
- node_creation_result 提供 status 和 value。成功必须有未初始化节点，失败必须为空；平台返回成功但节点为空时改为 CREATION_FAILED，错误结果附带节点时清空。创建中的 bad_alloc 转成 NO_MEMORY；其他异常仍传播，不将未知异常伪装成普通不支持。
- 新增 RESOURCE_BUSY、NO_MEMORY、CREATION_FAILED 状态，保留已有状态数值。RESOURCE_BUSY 表示平台资源占用或配置冲突，区别于 pipeline 控制操作竞争的 WOULD_BLOCK；本轮只提供错误表达，尚未实现 308G 资源冲突检测。资源在 init 阶段申请时，错误仍在 init 返回。
- sigma_308_factory 只支持默认 id 0 的 Sensor/ISP/SCL/frame_sink/linux_fb/VENC；test_factory 只支持默认 id 0 的 Sensor/ISP/SCL/frame_sink；hisi_factory 尚无实现，所有合法组合均不支持。默认 id 的逻辑映射未改变，没有向尚未适配的多实例返回虚假的成功。
- 临时保留单参数 create_hal_adaptor(type)，转发到 kDefaultNodeId 后仅返回指针。现有 app/demo、camera 仍经此入口创建，详细工厂错误尚不能透过原 pipeline 指针创建回调传递；下一步处理，不宣称 app 已能获取详细创建错误或节点已记录类型/id。
- 更新 camera_lifecycle_test 的工厂替身以匹配接口；新增 node_factory_test，检查创建时再次校验、不支持 id 不回退、查询无创建副作用、未初始化新对象、错误结果一致性、资源冲突反馈、内存失败和旧入口转发；test_sensor_test 补充真实 test_factory 的支持范围与新接口创建检查。均未编译或运行。
- 同类型同 id 重复创建仍生成新 HAL 对象，不在 factory 缓存或自动复用。平台设备独占、跨 factory 资源冲突保护仍需后续实现；现阶段不能安全地将重复默认实例当作独立硬件同时初始化。pipeline 的同名复用规则仍保留。
- 本轮仅静态检查，不编译、不上板，不改动 sv_element、设备分配、绑定方式或 app 业务配置。下一步才迁移 pipeline/app 的身份与错误传递，并移除临时旧入口。


### 21.5 pipeline/app 的统一身份与创建错误传递（第 3 步）

- node_creation_result 移到 hal_node_identity.h，供工厂及 pipeline 创建回调共用；pipeline 不包含工厂接口头文件、不持有工厂对象，不改变两者独立的职责。
- resource_request 新增 acquire_node(type, id, node_result_creator) 和按两端类型/id 连接的 connect；pipeline 新增 get_node(type, id)。内部统一使用 make_node_name 作为原节点表及连接表的名称，不新增第二套引用计数。保留字符串、自定义软件节点入口，供原有通用测试和直接节点管理使用；调用方不得用自定义名称冒充其他类型/id，节点本身尚未持有不可变类型/id，不宣称已经防止所有错误回调或名字冒用。
- acquire_feature_node 在首次创建时接收 status/value，工厂失败直接返回原 HAL 控制状态；错误结果携带对象时在状态锁外释放，成功但为空返回 CREATION_FAILED。原 HAL 控制状态均在 int8_t 可表示范围内，回调不得返回任意平台错误码。申请已存在节点仍不重复创建，资源共享及清理顺序不变。
- camera 按角色集中定义 Sensor、ISP、SCL、显示、录像 VENC 和文件的逻辑 id（当前均为默认 id），申请、查询和连接均引用相同定义。节点名称分别成为 sensor_0、isp_0、scl_0、linux_fb_0、venc_0、bitstream_sink_0；preview/recording 是功能名，保持不变。
- createCameraSensor 和 createRecordingEncoder 返回带状态的结果，保留工厂错误以及模式查询、选择、设置和编码配置错误，不再统一降为 UNSUPPORTED。准备失败仍通过现有机制撤回本次申请。
- 删除工厂单参数临时转发入口；camera、旧 demo 及相关测试调用显式传 id。旧 demo 的直接登记也使用统一名称生成，检查工厂创建状态。此项仅接口迁移，不重新设计旧 demo 的四阶段逻辑。
- pipeline_resource_test 增加统一身份查询、共享节点/连接、按功能释放、具体创建错误保留与自动回退、无效类型拒绝的用例；camera_lifecycle_test 增加工厂资源冲突反馈及清理后重试。CMake 为使用 pipeline 的测试目标补入 hal_node_identity.cpp。
- 本轮未编译、未运行测试、未上板，仅静态检查；不修改 308G 物理资源分配，仍只支持既有 id 0，不保证独立工厂重复创建同一 id 的硬件隔离。下一步先对齐两个 SCL dev 的实际资源映射，再实现第 4 步，不能直接假定 id 1 对应某个 dev。


### 21.6 308G 双 SCL 实例（第 4 步，先完成 adaptor/BSP）

- 用户已确认固定分配：SCL id 0 对应 ISP realtime0 dev，使用 HWSCL1/2，逻辑输出口 0/1；SCL id 1 对应 RDMA0 dev，使用 HWSCL0，逻辑输出口 0。逻辑 id 不直接等于 MI dev 编号。此分配替代此前单实例占用全部三个 HWSCL 的实现，第 15、17 节的单 SCL 三口描述属于历史布局。
- sigma_308_factory 对 SCL 支持 id 0/1，其他节点仍只支持既有默认 id。sigma_308_scl 按 id 决定端口数量、输入绑定方式及输出限制：realtime 口 1 最大 1920×1080，其余有效口最大 3840×2160；不保证范围内任意硬件组合均可用。裁切、尺寸、对齐、pull 复用和端口越界检查均针对本实例。
- 新增 bsp/308g/scl_instance.h/.cpp，进程内统一固定 HWSCL 分配，并串行执行本封装中的 sv_scl 获取及释放。用弱引用登记每类正在持有的 channel，防止同一逻辑 SCL 被多个 adaptor/factory 重复初始化；冲突在 init 返回 RESOURCE_BUSY，创建 HAL 对象本身不预留硬件。sv_element 继续负责 device 及 channel 分配和回收，不修改原框架。
- adaptor 持有资源封装及 BSP 引用，清理先撤回端点和 pull，再释放自身 BSP 引用，最后释放资源封装。init 后续失败通过局部对象逆序析构释放；如果外部端点仍持有 BSP 引用，弱引用登记仍拒绝重新申请。不得在本封装以外并发操作 sv_scl_dev 或修改 g_hwscl；这不是整个原框架全局线程安全的保证，也不支持与其他应用同进程代码混用原资源分配。
- pull 名称增加逻辑 SCL id，避免两个 dev 的相同 channel/port 编号产生重名。本轮不增加像素拷贝或新队列。
- 原 sv_scl 初始化、析构及 sv_graph 单节点工具仍有 SDK 错误未完整透传的边界；异常析构和第三方持有 BSP 对象时的并发访问不在本封装的完整保证内。尚未编译或上板，不宣称两个 dev 的启停隔离及资源回收已验证。
- 本轮只完成 adaptor/BSP，camera 尚未迁移：仍将录像配置到 scl_0 口 1 的 4K 请求会明确失败（该口现在对应 HWSCL2）；预览暂仍使用 scl_0 口 0。下一小步把预览改为 scl_0 口 1，把录像改为 ISP 口 1 → scl_1 口 0，不能在当前中间状态宣称录像准备可用。
- 待 Docker/板端验证：两实例端口数量及越界拒绝、ISP realtime/framebase 两种绑定、独立裁切与尺寸、同 id 重复 init 被拒绝、释放后重新申请、部分初始化失败后重试、只释放一路不影响另一路。camera 迁移完成后再验证预览/录像组合及动态增删；裸码流文件节点仍为后续独立任务。


### 21.7 camera 双 SCL 拓扑（第 4 步，app 接入）

- camera 为预览和录像分别定义 kPreviewSclId=0、kRecordingSclId=1；预览为 ISP 输出口 0 → scl_0 输入口 0 → 输出口 1 → linux_fb，录像为 ISP 输出口 1 → scl_1 输入口 0 → 输出口 0 → VENC → bitstream_sink。Sensor、ISP 和 Sensor→ISP 的连接仍由两个功能共同申请，SCL 及其下游各自管理。此项替代第 20 节及第 21.6 节所述 camera 中间布局。
- app 仅选择逻辑实例及端口，不引用 adaptor 的物理设备、HWSCL 或绑定类型。configureSclOutputPort 显式接收逻辑 SCL id，配置、查询、恢复回调均使用同一实例，预览为 170×304，录像按 recording_config 配置（默认 3840×2160、30fps）。
- 保留按申请操作逆序回退的流程。有效旧配置仍执行恢复；若输出默认继承了超过端口能力的尺寸（例如 scl_0 口 1 继承上游 4K），且该节点只有当前功能一个申请，则不重新写入无效默认尺寸，继续拆链及 deinit。若还有其他功能申请则返回错误并保留清理记录；不能以此跳过有效共享配置的恢复。该判断在 pipeline 释放控制权内查询引用快照，不修改 HAL 的计数规则。
- tests/camera_lifecycle_test.cpp 的软件替身提供两个 ISP 输出和两个独立 SCL 实例，按实例检查输出口数量、尺寸限制。检查录像通过 ISP 口 1 接入、双路尺寸隔离、两种顺序释放不停止另一功能、录像失败恢复有效 ROI 配置，以及预览默认尺寸超限时通过反初始化释放。软件替身允许动态连接，不能证明 308G 的动态连接支持。
- 当前平台边界：sigma_308_isp::connect_next/disconnect_next 仍拒绝 m_running 状态下的新增或拆除连接。双 SCL 方案新增独立 ISP→SCL 边，因此运行预览后再 prepareRecording、或公共 ISP 仍运行时 release 某一路，可能返回 INVALID_STATE 并保留清理记录。后续须单独设计 ISP 空闲输出口的动态连接与停止后拆链，不擅自停止公共 ISP，也不绕过原 sv_element 操作硬件。
- main 原有“先准备两项、再启动两项，结束先全部停止、再释放”的调用顺序未改。308G 工厂仍未提供 bitstream_sink 实现，录像实际准备仍会在文件节点处失败；本轮不顺带实现码流落盘。不能声称板端录像或动态双路操作已经打通。
- 仅执行静态检查和 git diff --check；未编译、未运行测试、未上板。待 Docker/板端验证双路 ISP 输出绑定、独立启停、释放与重新申请、部分失败后的资源回收；动态 ISP 和码流文件节点完成后再验证运行中增删及实际录像。


### 21.8 ISP → SCL 延迟绑定及独立分支释放（2026-12-12）

- 用户确认：prepare 只登记 ISP→SCL 并传递媒体规格；对应 SCL start 时调用原 sv_port_out::connect_next 建立实际连接；stop 停本分支并保留连接，release 拆除实际绑定及逻辑登记。不通过停启公共 ISP 实现分支增删，不修改 HAL/app 接口和原 sv_element。
- sigma_308_isp 用 m_connections 记录下游 HAL 节点及两端口，m_outputs 保留已经准备的 BSP 输出规格。get_output_media_info 以逻辑申请为依据，不要求已经实际绑定。运行中允许准备空闲输出口；向已有逻辑消费者所在口追加不同连接仍返回 WOULD_BLOCK。相同逻辑边继续由 HAL 统一复用、计数，不重复执行平台登记。
- sigma_308_scl 实现 prepare_input/release_input，用弱引用登记上游，不写入 sv_port_in::m_connect_port。prepare_input 为未配置的 SCL 输出保存默认媒体尺寸和帧率，供既有下游配置/绑定流程使用；不使能 ISP 输出，不建立 ISP→SCL 硬件边。SCL 输入媒体查询取已登记上游，输出媒体查询取本口配置，不能把查询成功当作已出流。
- start/start_with 共用 start_inner：检查逻辑输入，恢复自身 channel，启动本口隐藏 pull，最后执行 bind_input。实际绑定类型仍由 SCL 实例决定（realtime 或 framebase）；已有同一输入绑定时复用，不重复 connect。start 失败尝试 stop 本分支，不清除逻辑记录，依照 HAL runtime_failed 契约须 release 后重新 prepare。
- release_input 要求 SCL 已停止、输出下游及 pull 已清除；若实际输入已连接，先核对来源，再调用原 disconnect_inport。若绑定失败留下了已使能但没有消费者的 ISP 输出口，调用原公开 complete_disconnect 收尾，使端口使能缓存与关闭动作一起更新；关闭失败保留登记并返回失败，允许 release 重试。仍有其他消费者时不关闭该输出口。ISP 仅在 release_input 成功后撤回自己的逻辑连接记录。
- 原 sv_port_in::disconnect_inport 不透传 disconnect_up/MI_SYS_UnBindChnPort 的失败；sv_graph 单节点工具也不透传全部 SDK 启停状态。这些限制仍存在，不能声称所有硬件失败均可准确识别。绑定函数内部发生异常、SDK 失败后遗留部分硬件状态、实时与 RDMA 同时使用的兼容性仍须板端验证。
- 当前实现只适配支持 prepare_input 的 ISP 下游（目前为 SCL）；未实现该登记能力的下游明确失败，不退回 prepare 阶段实际导通。运行中的既有软件 pull 订阅增删仍未扩展。ISP 的输入来源不能在运行中更换。
- 本轮仅静态审查和 git diff --check，未编译、未执行测试、未上板；已有 camera 软件测试不能验证这次真实 adaptor 的 SDK 行为。后续 Docker/板端须检查：未 start 即 release、首次启动、stop/start 不重复绑定、预览运行时准备录像不新增 ISP 硬件边、启动录像才绑定独立口、任一路释放不关闭另一口、绑定失败清理及释放重试、全部释放后重新准备。
- 此节替代第 19 节“仅延迟 Sensor→ISP”和第 21.7 节“ISP 运行中一律禁止增删”的实现描述。main 仍保留先准备两项再启动的入口，码流文件节点尚未实现，本轮不宣称板端录像已打通。


### 21.9 308G 裸码流文件节点（2026-12-12）

- 用户确认首版同步保存裸码流，不新增写盘线程或队列。沿用 VENC 的取流、缓冲和软件分发能力，文件节点从回调中直接写入 H264/H265/MJPEG 字节，不解析后缀、不修改编码数据；同步慢写会阻塞原 VENC 取流线程，不能保证慢卡场景不丢帧。
- 新增 bsp/308g/raw_bitstream_file.h/.cpp：独立于 SDK 的同步文件写入器，互斥保护路径、fd、接收状态和错误状态；set_path 不创建文件，start 通过 O_CREAT|O_EXCL|O_WRONLY|O_CLOEXEC 排他创建，不覆盖或追加已有文件。write 处理短写和 EINTR；首次错误停止接收并记录录像不完整，已部分写入的文件保留供排查，不尝试补齐被拒绝的后续码流。
- stop 等待正在执行的同步写入结束，再 fsync、close。写入、同步或关闭出错时，首次 stop 返回失败，阻止换路径和重启；再次 stop 只确认资源已清理，不代表原录像完整。Linux close 返回错误时不重试同一个描述符，避免误关复用后的 fd。新一次成功 start 重置本次错误状态；错误日志保留。此语义是已确认的错误反馈及清理重试约定，不承诺修复损坏录像。
- 新增 bsp/308g/bitstream_file.h/.cpp，继承公共 sv_element_customize，提供 1 个软件输入、0 个输出，仅接受 H264/H265/JPEG subtype。start 才打开文件并打开回调入口；stop 前由 pipeline 先停止 VENC，避免原 sv_element 的 m_started 在回调与控制线程间并发读写。同步处理期间不保存 buffer 裸指针、引用或额外副本；停止文件锁与写入共用，返回后不再使用本次文件。
- 原 sv_render_file 在构造时打开文件，文件状态私有且没有写入/收尾错误反馈、排他创建及换路径接口，因此此处复用 sv_element_customize 的端口和分发机制，在本项目独立实现文件操作，不修改原 sv_render_file。
- 新增 hal_adaptor/sigma/sigma_308_bitstream_sink.h/.cpp 实现 HAL 路径和生命周期接口，通过软件输入端点接收 VENC 回调。m_active 包括启动/停止失败后的待清理状态；stop 失败保留该状态供重试，成功后才允许换路径、拆链和 deinit。输入 media_info 的像素格式返回 UNKNOWN，不把编码码流标成 NV12。路径可在 init 前后设置，init 本身不打开文件。
- sigma_308_factory 对 HW_TYPE_BITSTREAM_SINK、默认 id 0 返回支持并创建该 adaptor；不支持的 id 继续明确拒绝。原 camera 已负责 /sdcard 或 /tmp 目录选择、按编码格式生成文件名及四阶段调用，本轮不修改 app 调用或 HAL 接口签名，仅在 hal_bitstream_sink.h 注释中明确首次错误与清理重试成功的区别。新增文件由 hal_demo2.mk 已有递归源码收集，无需额外链接库。此实现替代此前“308G 无码流文件节点”的状态描述。
- tests/raw_bitstream_file_test.cpp 接入 CMake 独立测试目标，不依赖 SDK；覆盖路径校验、设置路径不创建、排他创建防覆盖、二进制字节原样写入、换路径、缺失目录，以及子进程通过 RLIMIT_FSIZE 制造真实短写/写入失败后的首次 stop 错误及再次清理。测试尚未编译或执行，不可描述为已通过。
- 本轮仅静态审查、源码收集检查和 git diff --check，未编译、未执行测试、未上板。待用户 Docker 编译与板端检查：预览+4K H264 写盘、文件非空且可解码、Ctrl+C 收尾、重复录制不覆盖文件、目录不可写/存储满错误及清理重试、释放录像不影响预览。H265/MJPEG 保存路径也需分别验证。VENC stop 只保证停止交付，不保证排空硬件尾帧；本轮不新增该保证，也不包含音频或 MP4。


### 21.10 通用显示查询接口（第 5 步，2026-12-14）

- 已确认：HAL 定义显示查询能力，adaptor/BSP 查询实际平台状态，app 兼容支持与不支持旋转查询的实现。新增 hal/hal_display.h，hal_display 继承 node，hal_linux_fb 改为继承 hal_display；不新增独立 rotate_disp 节点，不改变现有 factory 类型、节点身份或 pipeline 管理规则。
- display_size 表示像素宽高；get_panel_size 返回面板自身的物理像素分辨率，不随方向交换宽高。display_rotation 表示相对于面板正常方向顺时针的 0/90/180/270 度，不等于 ISP/SCL 图像旋转设置。
- get_rotation 查询实际方向；CONTROL_UNSUPPORTED 表示无法查询，不能据此认定屏幕物理上不能旋转。支持查询但本次读取失败须返回其他错误，不能伪装为不支持或成功的 0 度。app 的后续策略为：不支持时使用业务默认方向并停止轮询；暂时失败时保留现有配置，稍后重试。本轮仅定义契约，尚未实现 camera 策略。
- get_recommended_input_size 按当前方向、显示区域和平台限制提供建议输入尺寸；建议不代表当前输入，也不保证上游 SCL 支持。实际输入继续从输入 port 的 media_info 查询，不额外保存第二份当前输入尺寸。本轮不增加尺寸设置或旋转设置接口，后续如需要须另行确认。
- 三个查询接口默认返回 CONTROL_UNSUPPORTED，便于现有显示 adaptor 保持兼容；这不代表 308G 已实现查询。初始化后及运行中可以查询，具体平台可允许更早查询；成功时替换输出，尺寸必须非零，失败保持输出不变。查询是各次调用时的状态快照，多次查询之间方向可能变化，不承诺跨接口的一致快照。实现方须保护自身状态与平台读取的并发访问，不能借用 pipeline 控制锁代替节点内部同步。
- 显示查询不修改上游节点、链路或运行状态。camera 后续负责轮询、核对 SCL 能力、协调预览重配置及失败恢复；显示节点不直接回调 SCL 自动改尺寸，也不因预览方向变化擅自修改录像分支。
- 本轮仅新增 HAL 定义、调整 linux_fb 继承关系及更新本规则；未修改 308G adaptor/BSP 和 camera，未编译、未运行测试、未上板。下一步先核实平台的屏幕方向查询来源，再实施第 6 步，不能用固定方向假冒真实查询能力。


### 21.11 308G 屏幕方向查询（第 6 步的第一小步，2026-12-14）

- 用户确认查询来源为 /sys/devices/platform/soc/soc:gpio_keys/LcdSwitch_state，驱动值经板端实测修正为 0 表示竖屏、1 表示横屏（此前参考应用注释的映射相反）；HAL 暂按竖屏 ROTATION_0、横屏 ROTATION_90 映射，顺时针约定须上板核对实际安装方向。驱动只提供两个开关状态，不宣称能够识别四个方向。
- 新增 bsp/308g/screen_orientation.h/.cpp，独立于 SDK 与 HAL，通过 open/read/close 直接读取驱动，不运行 shell、不依赖 sv_stream_demo。每次调用使用自己的 fd、局部状态，不依赖 framebuffer 初始化或显示线程，可在初始化前及运行时查询；调用方仍须保证 adaptor 对象本身存活。
- 文件不存在或父路径不存在返回 unsupported；权限、读取、关闭失败及异常内容返回 failed，保持输出不变。读取处理 EINTR 和分段读取，文本长度设固定上限，只接受首尾可带空白的单个 0/1，拒绝空内容、驱动负错误值及多余字符；不使用 atoi 将无效内容误判为 0。Linux close 失败不重试原 fd。
- sigma_308_linux_fb 覆盖 get_rotation，将 BSP 结果映射为 HAL CONTROL_OK、CONTROL_UNSUPPORTED 或 CONTROL_INVALID_STATE。失败不改变输出，不伪装为 0 度；本轮未增加通用 I/O 错误状态，暂用 INVALID_STATE 表示读取失败。方法不访问 m_bsp 或 m_running，轮询不与 framebuffer 生命周期共享可变状态。
- 新增 tests/screen_orientation_test.cpp，使用真实临时文件检查两种方向、首尾空白、文件缺失、空内容、非法数字/字符、多状态、超长内容及读取目录失败，并检查失败保持输出；接入 CMake 的 SDK 无关测试目标。按全局规则未编译、未运行，不能宣称测试已通过。
- 本轮未实现面板尺寸或建议尺寸查询，未改变图像显示、SCL、camera 或原 sv_element。第 6 步尚未全部完成，第 7 步尚未开始。仅做静态检查；后续须由用户 Docker 编译并在板端检查两种屏幕位置返回值、真实方向约定、节点缺失和读取失败行为。


### 21.12 308G 面板尺寸与建议输入尺寸（第 6 步的第二小步，2026-12-14）

- 用户确认：显示节点建议完整显示区域，camera 决定画面比例及业务留白；不能在 adaptor 写死 170×304 的预览业务尺寸。面板像素尺寸与显存 stride、虚拟分辨率、毫米尺寸及业务预览区域不同。
- 新增 bsp/308g/display_geometry.h/.cpp，通过独立的只读 fd 和 FBIOGET_VSCREENINFO 查询本板 framebuffer 可见区域 xres/yres，不访问 linux_fb 对象的 fd、缓存或线程状态。该板驱动正常方向下可见区域对应面板原生像素尺寸，屏幕开关不修改此坐标系；查询拒绝非正常 variable.rotate，避免把驱动旋转后的尺寸当成原生尺寸。此平台映射假设仍须板端验证，不能推广到任意 framebuffer。
- sigma_308_linux_fb 实现 get_panel_size，成功返回正常方向像素尺寸，失败返回 INVALID_STATE 并保持输出。实现 get_recommended_input_size：查询真实屏幕方向与面板尺寸，90/270 度交换宽高，再按 NV12 的偶数宽高要求向下对齐；结果必须非零。不预留 UI 区域、不强制 16:9、不修改上游配置，也不保证 SCL 支持该尺寸。
- 旋转查询不支持或暂时失败时，建议尺寸查询传递对应错误，不以默认方向假冒实时建议；app 后续可对不支持平台采用业务固定尺寸。查询在初始化前及运行中均可调用，各次读取使用局部对象和独立 fd；多次查询不保证是同一时刻的快照，方向变化后的重配协调属于 camera 的后续职责。
- 本轮不改变当前显示、连接、SCL 或 camera；现有图像显示仍沿用原流程。新增 BSP 源码由 hal_demo2.mk 的目录收集规则自动纳入，无需修改构建文件。仅静态检查和 git diff --check，未编译、未执行测试、未上板。
- 第 6 步三个 HAL 查询接口已具有 308G 代码实现，尚待 Docker/板端验证：面板原生尺寸、开关与角度映射、竖横建议尺寸、异常失败及现有显示回归。第 7 步 camera 轮询和停启重配尚未开始；不能将本步描述为应用已支持自动旋转预览。


### 21.13 camera 屏幕方向轮询（第 7 步的第一小步，2026-12-14）

- 用户确认本轮仅轮询、记录方向变化，不重配 SCL、显示或 pipeline。新增 camera::pollDisplayRotation，由 main 的原循环按具名 kDisplayPollInterval（100ms）调用；与其他 camera 控制操作同在主线程串行执行，不新增后台线程，也不扩大 camera 的线程安全承诺。
- 仅预览已准备时允许查询；经 pipeline 获取显示节点并调用 hal_display::get_rotation。首次成功记录初始方向，后续方向变化时记录新方向；连续相同方向不重复打印。查询结果仅作为观测记录，不能解释为当前图像已经完成对应旋转。
- CONTROL_UNSUPPORTED 后记住不支持状态，后续轮询不再调用节点，直到重新准备预览。其他失败保留原方向，后续继续读取；日志仅在错误状态变化或恢复时输出，避免每 100ms 重复刷屏。不支持或读取失败不使 main 退出，不停止预览或录像。
- resetDisplayRotationQuery 为具名复位步骤，在新一次预览准备成功和 releasePreview 时清除查询状态；重复 prepare 已准备功能不复位。release 开始后预览已不允许轮询，清理失败仍沿用原有 release 重试规则。记录使用 known 标志区分未查询与真实 0 度，不以初始枚举值冒充查询结果。
- tests/camera_lifecycle_test.cpp 补充显示查询替身与用例：未准备/已释放拒绝、只查询一次不支持实现、重新准备后重新检测、临时失败可重试、方向变化后继续查询、轮询不触发任何节点配置或生命周期操作。测试尚未编译或执行。
- 本轮修改 camera.h/.cpp、main.cpp、上述测试及本规则；静态检查和 git diff --check 不等同于编译或上板通过。第 7 步的停启、拆链、重配及失败恢复仍未实现，目前转动屏幕只产生方向日志，不会改变预览图像尺寸。


### 21.14 camera 预览尺寸重配置与失败恢复（第 7 步的第二小步，2026-12-14）

- 用户确认复用 preview 的 release/prepare/start，暂不新增 pipeline 局部拆链接口。pollDisplayRotation 在首次观测及后续轮询中计算目标尺寸，检查通过且与已保存尺寸不同时才重建预览；不等待下一次旋转事件才处理开机横屏。此节替代第 21.13 节“轮询只记录、不重配置”的阶段行为。
- camera 用具名常量保留原预览的 170:304 业务比例，横屏交换比例；按显示建议区域与 SCL 最大能力内接计算尺寸，向下满足 NV12 偶数及 SCL 对齐要求，并核对最小尺寸。默认 170×320 区域得到 170×304，横屏 320×170 得到 304×170。相同尺寸不拆链，建议查询不支持时保留固定预览；其他查询或参数错误在拆链前返回，不改变现有资源。该策略不动态修改公共 Sensor 模式或裁切，只沿用完整输入缩放。
- buildPreviewOutputConfig 为具名计算/检查步骤，m_preview_output 保存预览业务申请的配置，m_display_rotation 保存真实观测，m_preview_running 单独记录成功启停状态，不能将屏幕方向观测等同于图像旋转已生效。建议尺寸生成后再次读取方向，若与首次方向不同返回 WOULD_BLOCK，等下次轮询；这不保证方向不会在重建期间再次变化，后续轮询继续协调最新状态。
- reconfigurePreview 保存原配置和运行状态，先 releasePreview，再以新尺寸 preparePreview，原来运行时才 startPreview；原来只是准备的预览不会被自动启动。预览专属 SCL、pull、FB 可能重新申请，成本高于局部重配；公共 Sensor/ISP 及其连接仍由 pipeline 的功能申请和运行申请保护，不能通过整图 stop/clear 完成重配置。录像配置和运行请求不变，真实硬件是否完全无扰动仍须上板验证。
- 新准备或启动失败时，restorePreview 先释放失败尝试，再按保存的旧尺寸重新准备，并按原状态启动。清理失败立即停止恢复，保留 pipeline 的未完成清理记录；旧配置仍保存，不继续创建新链路。日志分别记录目标失败及恢复结果，不将恢复成功当作本次修改成功。
- 任一已开始拆建的失败都会记录 m_preview_reconfiguration_error，暂停自动重配，包括旧预览已成功恢复的情况，避免 100ms 轮询反复拆建。轮询返回原始修改错误；清理/恢复错误通过日志及 pipeline 原有清理记录反馈。调用方显式 releasePreview 清理，再 preparePreview 后重新尝试；暂时查询错误不设置此阻断。release 和 prepare 的原有失败清理契约继续适用。
- configurePreviewOutput 改为应用保存的业务配置；成功显式释放后恢复默认竖屏配置。内部重建在释放后写入目标配置，恢复时写入旧配置；轮询不因内部 prepare 复位而丢失本次真实方向观测。main 仍串行轮询，不新增线程；camera 控制接口仍要求调用方串行调用。
- camera_lifecycle_test 增加建议尺寸替身和用例：首次横屏自动重建、保留 170:304 比例、录像运行时不停止公共源和录像节点、准备失败恢复旧尺寸、失败后不循环拆建、未启动预览重建后不自动启动、建议尺寸非法时不拆链、停止失败保留清理并允许显式重试、新链路及旧链路启动均失败后仍可清理。旧的仅方向查询测试继续验证尺寸建议不支持时不改链路。上述测试均未编译或运行。
- 本轮只静态检查和 git diff --check，未编译、未执行测试、未上板。第 7 步已有代码，但仍须 Docker 编译及板端验证：开机横屏、来回旋转、仅预览/预览加录像、准备状态旋转、失败恢复、Ctrl+C 清理及资源再申请。尺寸交换不等于像素旋转已正确；FB 保留现有映射行为，旋转显示方向与实际面板安装、SDK 动态解绑和公共资源隔离仍属待验证项。


### 21.15 屏幕开关方向映射修正（2026-12-14）

- 用户板端实测：横放时 LcdSwitch_state=1，竖放时为 0。此前参考另一应用注释得到的映射与实际相反，导致横放请求 170×304、竖放请求 304×170。
- screen_orientation.cpp 修正为 0→portrait、1→landscape，头文件及 screen_orientation_test 同步更新；HAL 的竖屏 0 度、横屏 90 度约定保持不变。未修改 ISP、FB 像素映射或 camera 缩放策略。
- 本次仅纠正方向识别和尺寸选择，不能据此宣称已解决拉伸或景物朝右；像素方向和完整输入缩放为竖向尺寸的问题仍需继续处理。板端应先核对横放日志 304×170、竖放日志 170×304。
- 未编译、未执行测试、未上板复测；仅做静态检查。原始驱动值来自用户实测，不表示修改后的效果已经验证。


## 22. 拍摄方向、自适应与录像预热：已确认方向（2026-12-15）

### 22.1 用户模式与首版范围

- 用户模式规划为“锁定横拍、锁定竖拍、自适应”。首版只实现自适应；另外两种模式保留为后续需求，不宣称已提供接口或实现。用户偏好及业务方向决策属于 app/camera，HAL/adaptor 提供平台能力，不替用户选择模式。
- 自适应以屏幕实际方向确定目标拍摄方向，并选择匹配方向的 sensor setting。屏幕竖放时用户显式指定横向录像尺寸，必须报告错误，不自动改为锁定横拍，也不为满足该非法请求将 sensor 切为横向；横放时指定竖向录像尺寸同样按方向冲突拒绝。失败不得覆盖已经准备好的有效录像配置。
- camera 需要分别记录用户模式、当前实际 sensor setting 及其输出比例、屏幕最新状态和已准备录像配置。比例依据 setting 的实际输出宽高，不使用 ROI 宽高冒充输出尺寸。尚未协商完成的目标方向与当前实际模式不能混淆。
- 不允许用非等比例缩放将当前 sensor 图像直接塞入方向或比例不匹配的录像尺寸。录像尺寸在 prepareRecording 阶段完成校验和确定；宽高方向一致只是必要条件，还需核对实际图像比例、能力及对齐要求。精确比例容差、可选录像尺寸表达方式等接口细节尚待确认，不能未经讨论默认引入裁切或静默改写用户尺寸。

### 22.2 公共源保护与录像运行阶段

- 长期需要同时提供两类预览策略：保持 sensor setting、按实际图像比例显示并留黑边；以及按拍摄方向切换 sensor setting。不能仅靠交换 SCL 输出宽高实现像素旋转，也不能因此造成拉伸。最终用户设置如何表达这些策略，仍需结合三种拍摄模式细化。
- 录像 startRecording 成功后锁定本次 sensor setting，直到 stopRecording 完成；运行期间屏幕变化或用户修改模式只保存最新要求，不改变录像公共源。其他 feature 也可能阻止公共源变化，不能只硬编码“录像是否运行”，也不能用节点引用次数代替配置及运行限制判断。
- stopRecording 完成即可解除录像的运行限制，不要求等待 releaseRecording。若其他 feature 仍限制切换，仍不得改变公共源。录像停止与之后的方向调整/重新预热是不同结果，不能将后续预热失败描述为录像仍在运行。

### 22.3 录像预热与 setting 切换

- prepareRecording 决定录像所支持的比例、配置和准备资源，不锁住 sensor setting。startRecording 负责使能已准备的模块/端口，不在 start 临时选择方向、切换 setting 或修改尺寸。
- 已 prepare 但未运行的录像资源对旧 setting 存在配置依赖。当合法的方向调整需要更换 setting 时，由 camera 协调：释放旧录像预热资源，再切换公共源及相关链路，最后按新 setting 重新校验并 prepareRecording，恢复此前的预热状态。不能假定旧 VENC 配置可直接复用，也不能让 BSP sensor 自行释放录像资源。
- 录像运行时延后这些动作；stopRecording 完成后，依据最新用户模式和当前屏幕状态重新计算目标，而不是无条件恢复录像前模式。只在实际选中的 setting 变化时重建相关资源；连续请求的协调及具体调度接口后续设计。
- 释放失败不能继续切换；切换或重新预热失败须反馈并保留恢复/清理所需状态。跨 feature 的申请保护、失败回退、旧配置恢复、运行限制的具体实现仍需分步敲定，不能将此节当作已实现的事务保证。
- 本节记录已确认需求和实现边界。本轮只更新规则文档，不修改 app/HAL/adaptor/BSP 代码；现有 recording prepare 仍申请公共 Sensor/ISP/SCL，方向选择和预热职责尚未按本节重构。后续需分步实施并由用户 Docker 编译、上板验证。


### 22.4 编码候选规格查询（2026-12-15）

- 用户确认：自适应切换后默认采用对应比例下、满足链路要求的最大尺寸；用户可在支持列表内明确选择，方向冲突或列表外请求应报错。本轮只实现候选查询，camera 的筛选、默认最大项选择及预热切换尚未接入。
- hal_venc 新增 venc_profile 与 get_supported_profiles，包含编码格式、宽高、有理数帧率及 recommended_bitrate_bps（bit/s）。默认返回 UNSUPPORTED，保持原 adaptor 兼容；成功替换列表，失败保持输出。候选不是当前整条链路的可用性保证，仍需 camera 检查 Sensor 实际比例、SCL、平台资源和当前配置；set_config 不因新增列表变成仅允许表内配置的接口，用户列表限制后续由 camera 落实。
- bsp/308g/venc_profiles.h/.cpp 本地维护候选，adaptor 转换为 HAL 数据。配置数值参考另一应用 ICameraPipe.h 的 ENCODE_INFO_DEFAULT 及两张 UVC 码率表，不包含或链接该应用；H264 缺失尺寸参考默认表，H265 沿用同尺寸 H264 建议码率，MJPEG 未提供参考码率的尺寸不声明。
- 旧表 N*1024 经 sv_venc 再乘 1024，候选以 N*1024*1024 bit/s 保存；例如 80 档为 83886080 bit/s，不是 80000000 bit/s。HAL 字段和 BSP venc_settings 均明确码率单位，原 SDK 设置的精确 bit/s 路径保持不变。
- 首版仅列 30fps；当前 VENC/SCL adaptor 高度上限为 2160，因此暂不声明 1728×3072、1512×2688、2880×2880 或 120fps 等参考规格。竖向先列 1080×1920、720×1280；高竖向规格后续适配确认后开放，不通过调换宽高绕过当前限制。
- 表为本平台计划候选，不代表每组已上板验证；未编译、未执行测试、未上板。本轮仅静态核对表项与当前配置限制、单位换算及 git diff --check。未修改 app、Sensor 切换、录像 prepare/start 或显示策略。


### 22.5 app 录像规格选择基础（2026-12-15）

- 新增 recording_request 表达用户意图：尺寸默认 automatic_maximum，或显式宽高；码率默认 recommended，或显式非零 bit/s。保留 recording_config 作为具体执行参数，旧 prepareRecording(recording_config) 不改变行为，不悄悄忽略自动选择标志。resolved_recording_config 同时保存请求与解析结果，供后续 camera 集成；本轮 camera 尚未持有或使用这份结果。
- 新增 app/camera/recording_selection.h/.cpp，具名校验、筛选及选择函数只执行计算，不创建节点、不查询屏幕、不切换 Sensor，不修改现有资源。输入为用户请求、目标方向、当前或待采用 Sensor 实际输出规格、SCL 能力及编码候选；上下游实际硬件配置仍须 prepare 时校验。
- 首版无裁切、无上采样，严格按交叉相乘判断候选与 Sensor 输出比例相等，不使用浮点容差或 ROI；帧率按有理数比较，候选帧率须等于请求，Sensor 须覆盖请求。筛选编码格式、方向、宽高范围和 SCL 对齐。方形候选不作为横/竖自适应候选。严格比例可能排除近似比例规格，后续如需容差必须另行确认。
- filter_recording_profiles 返回当前条件下的候选列表，供后续业务呈现；自动最大模式按像素数选最大项，平局保留首项。显式尺寸须命中筛选后列表，方向冲突返回 INVALID_ARGUMENT，列表外/比例或能力不符返回 UNSUPPORTED，不交换宽高。推荐码率取表项 bit/s，显式码率保留原值并由后续编码器校验。失败不修改调用方的列表或解析结果。
- 新增 tests/recording_selection_test.cpp 并登记 CMake 独立目标，覆盖自动最大、显式尺寸及码率、有理数帧率、方向冲突、列表外、SCL 限制、Sensor 比例/帧率、格式过滤、参数非法及失败保持输出。按全局规则未编译、未执行测试；仅静态检查与 git diff --check。
- 本轮不修改 camera.h/.cpp、main 或任何平台链路。现有 main 仍传入具体 recording_config，仍使用旧 prepare 流程，不能声称已经自动选择最大尺寸或按屏幕切换 Sensor。下一步再接 camera 请求、查询和准备流程，以及共享资源/录像预热协调。


### 22.6 camera 请求入口与最终配置登记（2026-12-15）

- camera 新增 prepareRecording(recording_request) 重载，保留 recording_config 的旧具体参数入口和 main 调用。新入口在同一 prepare_feature 回调中先申请现有公共源及录像 SCL，取得 Sensor 实际模式和 SCL 能力，查询 VENC 候选，调用选择函数，再配置 SCL/VENC 和下游；筛选失败走原 pipeline 撤回流程。startRecording 不参与规格选择。
- resolveRecordingRequest 为具名步骤，经现有显示节点查询实际方向；无预览时创建未初始化显示对象用于平台允许的早期查询，不启动预览。显示类型不支持或方向查询返回 UNSUPPORTED 时，按实际 Sensor 方向筛选；查询暂时失败则返回错误，不能伪装为默认方向。308G 支持初始化前查询，其他实现若需初始化则会返回错误，后续可独立扩展该场景。
- 此阶段不切换 Sensor：已有源复用其当前模式，无源时仍采用首版 3840×2160@30 的初始化目标（具名 kInitialRecordingSensorMode）。若屏幕与实际源不匹配则筛选失败，不拉伸、不私自切换。录像无需依赖预览存在；独立录像仍可申请源，但首版竖屏新请求在模式切换实现前可能明确失败，不能宣称自适应已完整实现。
- 候选查询使用临时、未初始化的 VENC 对象，不申请编码硬件；之后由原创建流程生成并配置实际节点。这样仍由 pipeline 管理实际资源、不缓存第二个编码实例；会产生一次额外轻量对象创建，不承诺所有平台对象创建完全无成本。
- m_recording_request 保存成功准备的用户意图，m_recording_config 保存执行配置。只有整个准备成功才发布请求；失败恢复此前配置，pipeline 未完成清理记录仍保留。getRecordingSelection 返回成功准备的新入口对应请求与配置副本，未准备或仅用旧入口时返回 INVALID_STATE，失败不改输出。release 成功后清除请求记录，停止录像仍保留预热配置。
- 新入口重复同一请求幂等，自动尺寸/推荐码率中未使用的字段不参与等价判断；不同请求不覆盖已准备或运行中的录像，须先释放再准备。用户方向或显式尺寸冲突仍由选择函数返回错误。旧具体配置入口暂未接入支持列表过滤，不能将新规则描述为所有入口均已迁移；main 后续待公共源切换/预热协调完成后再迁移。
- camera_lifecycle_test 的编码替身提供候选，并新增无预览自动最大、建议码率、同请求幂等、拒绝覆盖、释放后显式尺寸、方向冲突、后续文件资源失败不发布结果、回退后重试、屏幕与源不匹配拒绝等用例。CMake camera_lifecycle_test 增加 recording_selection.cpp；SDK 构建由现有 app 递归收集源文件。
- 本轮仅静态检查和 git diff --check，未编译、未执行测试、未上板。下一步仍需公共 Sensor 模式切换、依赖 feature 保护、录像预热释放/重建及失败恢复；当前代码不能解决竖屏拉伸或自动切到竖向 Sensor setting。


### 22.7 Sensor 初始化后换档契约（2026-12-15）

- 用户确认 set_mode 不应在 HAL 长期限定为 init 前调用。本轮修订 hal_sensor.h：init 前选择待用模式，init 后已停止时允许请求重配置，运行中首版拒绝。HAL Sensor 对象可保留，内部 BSP 是否重建由 adaptor 决定；不因底层暂时只能重建就要求 App 销毁 HAL 对象。
- 调用方先协调所有受影响 feature 的运行与配置需求、旧连接及下游准备；不能只见 Sensor 已停止就更改公共源。平台暂不支持初始化后换档可返回 UNSUPPORTED；仍有旧连接或清理未完成可返回 INVALID_STATE，不能在 set_mode 内静默修改其他 HAL 节点或拆除其连接。
- 设置成功须保持已停止、不向业务下游送帧，get_mode 和本节点 media_info 反映新规格；不代表 ISP/SCL/VENC 自动适配。失败须保留或恢复旧模式；恢复失败须报错并使模式/媒体查询和 start 拒绝使用未确认硬件状态，直到显式恢复或完成 deinit/init。不能仅恢复缓存来伪装硬件恢复。
- 308G 调查结果：公共 sv_vif::set_resolution 已存在，内部 destroy_vif→devgroup set_resolution→init_vif，并刷新输出口规格，但 init_vif 返回值未检查。sv_sensor::set_resolution 会 Disable→SetRes→Enable，并刷新帧率；组级换档会刷新 VIF 输入属性。这不是安全的单纯缓存更新，也没有提供完整失败回退。不得直接移除 sigma_308_sensor 的 m_bsp 拒绝条件就宣称完成初始化后换档。
- 旧第 11、14 节关于只允许 init 前的描述保留为当时及当前 adaptor 的实现范围，由本节替代其作为 HAL 长期接口约束的含义。本轮未修改 sigma_308_sensor，当前仍会拒绝已初始化 set_mode；其后续实现须独立完成同步、状态检查、底层重配与校验、失败恢复及无法确认时的拒绝策略。不能将新头文件契约描述为 308G 已实现能力。
- 本轮仅修改 hal/hal_sensor.h 和本规则，未修改原 sv_element 或其他节点，未编译、未执行测试、未上板；仅静态检查与 git diff --check。下一步先实现 308G 已停止且无旧连接时的重配置，随后再接 camera 的公共源协调。


### 22.8 308G 已初始化 Sensor 的停止状态换档（2026-12-15）

- sigma_308_sensor::set_mode 增加已初始化路径：要求 HAL 源已停止、无逻辑下游、无实际输出连接、输出端口未使能，且本 adaptor 独占其 VIF shared_ptr。状态不满足返回 INVALID_STATE，不擅自断开旧链路。此处 shared_ptr 持有数只保护内部 BSP 对象重建，不是替代 pipeline 的业务引用/运行计数，跨 feature 配置许可仍由 camera 后续协调。
- HAL 对象保留，reconfigure_mode 保存旧模式编号/帧率，释放旧 VIF 后调用具名 init_inner 创建目标 VIF。复用原 get_instance 的有返回值初始化，不直接采用缺少 init_vif 返回检查的 sv_vif::set_resolution；原 sv_element 不修改。新对象的输出未绑定/未使能，HAL m_running 保持 false；底层 Sensor 本身可能为准备而启动，但不能因此向业务下游送帧。
- BSP sensor_mode_matches 用 MI_SNR_GetCurRes/GetFps 核对返回值、实际模式编号、输出尺寸和帧率。init_inner 在原 VIF 元数据检查外增加实际 SDK 核对及输出空闲检查；同模式重复设置只核对、不重建。VIF 端口描述继续沿用原框架 ROI 语义，不在本次改写为 Sensor stOutputSize；两者在初始化中分别核对。
- 目标初始化失败或抛异常时，用旧编号/帧率重新创建旧源；返回原始设置错误，日志记录恢复结果。新旧均失败则 m_mode_uncertain 保持 true，get_mode、media_info、start、connect 及再次 set_mode/init 拒绝继续使用；只能显式 deinit 收尾后重新 init。即使重复设置原模式时硬件查询失败，也置为不可确认状态，不假装仍可安全启动。
- init/deinit、设置与查询复用实例 m_state_mutex；内部 init_inner/reconfigure_mode 不重复上锁。query_supported_modes 仍可用于查询能力，不代表硬件已经恢复。deinit 不修改已选配置，后续 init 用旧模式再次创建；没有自动重启、不触碰 ISP/SCL/VENC 或其他 feature。
- 该方案不会承诺所有硬件清理错误可观测：原 VIF/组/Sensor 析构仍有 SDK 失败未透传，端口状态缓存不等于硬件测量，也没有覆盖绕过本 adaptor 直接使用原 SDK 单例的代码。VIF 独占检查不能证明整个 SDK 硬件没有外部使用者，仍禁止与其他应用同时占用同一硬件。恢复成功的判断基于原初始化返回、端口状态和实际 Sensor 查询，不是实测出帧。
- 本轮未修改 camera，公共源切换调度和录像预热重建仍未接入。未编译、未执行 SDK/板端测试，仅静态检查与 git diff --check；必须由用户验证：未初始化设置、初始化未连接换档、停止并拆链后换档、仍连接/运行拒绝、同模式不重建、目标失败旧模式恢复、恢复失败拒绝查询启动、显式 deinit/init 重试和反复横竖切换。不能将软件路径已写入描述为上板换档已通过。

- 静态审查补充：原 sv_vif 工厂在 group 已登记静态强引用后分配 VIF，极端分配异常可能留下尚无 client 的 group；原框架未提供本 adaptor 可调用的完整清理入口。此时显式 deinit/init 也可能失败，需进程重启或平台级恢复，不能保证所有恢复失败都能原地重试成功。本轮不修改原框架。


## 23. 保留申请关系的 pipeline 重配置基础（2026-12-15）

### 23.1 接口与范围

- 用户确认：camera 表达业务重配置，pipeline 保护申请和控制顺序，adaptor 执行平台配置。不得用临时 feature 保住 Sensor，也不通过整个 feature release/prepare 来替代重配置。本轮实现 pipeline 基础，camera 和具体平台尚未接入。
- 新增 reconfiguration_plan，包含参与 feature 名单、按序执行的 apply/rollback 变更步骤，以及成功后更新的具名释放恢复操作。reconfigure_features 固定 HAL 对象、节点集合、端口及逻辑拓扑，不增删节点/连接，不扣减节点或连接申请。
- 配置回调只重配参与节点及其内部 BSP；若需 deinit/init 必须保留 HAL 对象，不能自行修改 pipeline 申请、拓扑或其他节点。业务许可由 camera 检查，例如正在录像不得参加 Sensor 换档；pipeline 无法从 feature 字符串判断它是录像，也不假装已经实现通用业务协商。

### 23.2 具名配置与预检查

- resource_request::configure 新增 key 参数，同一 feature 内非空 key 唯一；原匿名入口保留兼容。所有参与功能的配置恢复操作必须具名，且计划 cleanups 对每个操作恰好提供一次 restore_on_release，未变化的也须明确提供。遗漏、重复、空函数、匿名配置、未知 feature 或不健康准备状态在停流前拒绝。
- 配置 apply/rollback 是本次变更和失败恢复，restore_on_release 是将来功能释放时执行的恢复操作，两者含义不同。所有重配与恢复运行成功后才用 noexcept swap 提交释放操作更新；失败继续使用旧记录。原回调捕获对象在状态锁外析构，避免析构查询 pipeline 死锁。
- 对参与功能的全部节点检查申请归属；共享节点还有未声明的 feature 时返回 RESOURCE_BUSY。涉及的边两端及所有申请者必须都在范围内，不用引用次数猜配置兼容性，也不会默默停止未声明的功能。首版按完整 feature 子图处理，不能只申报一个公共节点却漏掉受影响分支。

### 23.3 暂停、绑定与运行恢复

- 新增 hal_pipeline_reconfiguration.cpp 独立组织流程，沿用 control_lock/external_call。回调可同步查询 pipeline，控制重入/竞争返回 WOULD_BLOCK。回调执行时不持状态锁，但保留控制权；回调不能保存 request、异步修改 pipeline 或绕过范围直接操作其他节点。
- 保存参与功能原运行状态和每个节点的运行申请，整个子图统一按上游到下游停止，共享节点只停一次；不能逐 feature 停止而让共享源继续推给已停消费者。节点/边的准备引用不变，运行申请随实际停止逐项撤回，失败保留未完成部分。
- 逻辑 edge 增加 binding_active，临时解除 adaptor 连接但保留 m_edges 和申请集合。按下游到上游拆绑定，配置成功后按上游到下游重建连接，再按下游到上游恢复原运行节点及申请。仅准备未运行的功能不自动启动。
- start 部分失败或抛异常先登记待停止状态。connect 的返回错误与抛异常按第 23.10 节区分，普通错误不保留本次连接，异常保留待清理状态；disconnect 返回错误仍保留记录，不将 INVALID_STATE 等同于“无需清理”。现有具体平台能否满足每条失败路径仍需逐一适配验证，不能将通用基础实现等同于 308G 全部失败路径可恢复。

### 23.4 回退、重试与生命周期

- apply 前记录回退范围，失败步骤本身也执行 rollback；按相反顺序回退，成功撤回的步骤不重复执行。恢复先停止残留运行，再清除绑定、恢复旧配置、重建旧绑定、恢复旧运行。reconfigure_features 返回原始错误；reconfiguration_status=OK 表示已恢复，非零表示仍有待恢复记录，执行中可查询到 WOULD_BLOCK。
- retry_reconfiguration 继续尝试恢复旧配置及旧运行，不是重新申请目标配置。恢复未完成时拒绝普通 prepare/start/stop/release 和再次重配，保护原申请记录；查询仍可使用。计划回调被保留到恢复完成，捕获对象必须保持存活，不能捕获函数返回后已失效的局部引用。
- 恢复成功后撤销重配记录，原节点仍登记且申请不变。析构先尽力重试恢复，再沿用原尽力清理流程；析构不保证解决永久 SDK 故障，应显式处理重配错误和恢复结果。恢复永久失败时不承诺能够在不修复底层问题的情况下释放全部资源。

### 23.5 验证与待接入项

- 新增 tests/pipeline_reconfiguration_test.cpp，使用真实 pipeline 和可控软件节点，覆盖执行顺序、引用和对象保留、具名释放更新、部分 apply 异常及回退失败重试、共享申请者遗漏拒绝、两个共享功能运行恢复、停止/拆绑失败重试、重绑/启动部分失败、多步骤逆序回退、未启动状态保持、重复配置 key、遗漏释放更新及三节点链中途重绑失败。测试尚未编译或执行。
- CMake 新增独立测试目标，所有显式引用 hal_pipeline.cpp 的测试补入新重配源文件；生产及 SDK 原递归源码收集保持不变。本轮仅代码静态审查、源文件登记检查和 git diff --check，未编译、未运行测试、未上板。
- camera 仍使用原释放/准备式预览尺寸调整，匿名配置尚未迁移；308G 的实际 Sensor/ISP/SCL/VENC 重配回调也未接入。下一步先迁移 camera 的配置恢复 key，再组织业务重配计划及录像预热策略；不能宣称自适应模式切换或竖屏拉伸问题已解决。


### 23.6 camera 的 SCL 配置恢复登记具名化（2026-12-15）

- configureSclOutputPort 改用具名 resource_request::configure，预览、录像共用 makeSclOutputConfigKey，按统一节点名称和逻辑输出口生成 key（例如 scl_0.output_1、scl_1.output_0）。key 属于所属 feature 的配置记录，不增加节点、边或业务功能，不使用物理设备编号。
- key 生成集中在 camera 的静态具名函数，后续构建重配计划时复用，不在调用点复制字符串或散落实例/端口号。当前 apply、restore、旧配置快照、能力校验、失败回退及 release 顺序保持不变。
- 本轮只修改 app/camera/camera.h/.cpp 和本规则，不接入重配执行，不改变现有 Sensor/预览/录像行为。第 23.5 节“匿名配置尚未迁移”是此前状态，本步已迁移 camera 当前唯一 configure 调用点；后续新增可重配配置同样必须具名。
- 仅静态检查与 git diff --check，未编译、未执行测试、未上板；既有 camera 生命周期测试仍用于后续验证配置恢复行为，下一步实现 camera 业务重配计划。


### 23.7 输入规格就绪后的节点配置阶段（2026-12-15）

- 用户确认：不能统一在所有连接断开时配置 SCL，因为它需要上游输入规格。重配计划新增 input_ready_configuration（node_name、apply、restore）及 input_ready 列表；不在 HAL pipeline 写 SCL 特例，不引入平台类型。
- global changes 仍在全部绑定解除后执行，适合 Sensor 模式或与输入无关的内部资源重建。input_ready 按参与节点的拓扑顺序执行：当前节点所有输入连接已经通过 adaptor 登记或绑定，下游输出尚未连接，所有节点仍停止；配置成功后才恢复当前节点输出连接。这里“连接就绪”沿用 prepare/connect 语义，不代表硬件已经开始出流。
- 每节点最多一个 input_ready 操作，可在回调中组合本节点的多个具名步骤。验证要求节点存在、属于参与子图、apply/restore 均非空且节点不重复，停流前拒绝非法计划。允许 changes 为空且只使用 input_ready，原有 global-only 计划保持兼容。
- 失败恢复顺序调整为：停止残留运行、拆除已有绑定、逆序撤回 global changes，然后按旧拓扑重建输入，在每个节点输入就绪后执行 restore，再连接该节点下游，最后恢复原运行。input_ready 的 restore 是可重复执行的旧配置设置，不是资源引用扣减或仅撤销已执行 apply 的函数；即使目标 apply 尚未到达该节点，也会在恢复旧链路时调用 restore。
- 恢复失败后的 retry 会重新拆除已恢复的部分连接，所以可能再次调用已成功的 input_ready restore；调用方必须保存旧配置并保证可重复设置。失败状态、普通控制阻断、节点/连接申请保留、原运行状态恢复、具名 release 更新仅成功后提交等规则不变。
- tests/pipeline_reconfiguration_test.cpp 新增输入已连接且输出未连接时配置、配置失败及旧配置恢复失败后重试、仅节点配置计划、未知/重复节点停流前拒绝、全局失败使节点 apply 未执行仍恢复旧配置等用例。测试尚未编译或运行。
- 本轮修改 hal/hal_pipeline.h、hal/hal_pipeline_reconfiguration.cpp、tests/pipeline_reconfiguration_test.cpp 及本规则；仅静态检查和 git diff --check，未编译、未执行测试、未上板。camera/308G 尚未接入此新阶段，不宣称已经解决自适应 Sensor 切换或竖屏拉伸。


### 23.8 camera 预览尺寸调整接入保留节点的重配计划（2026-12-15）

- 本轮先迁移既有预览尺寸调整，不一次接完整公共源换档。reconfigurePreview 改为构建仅 preview 参与的 pipeline 计划：SCL input_ready 设置新输出，restore 重设操作前实际尺寸；不再调用 releasePreview/preparePreview，不替换 Sensor/ISP/SCL/FB 的 HAL 对象，不更改节点或连接准备申请。
- m_preview_release_config 在初次 configureSclOutputPort 成功时保存 prepare 前的恢复基线；重配成功后具名 cleanup 仍使用这份基线，而不是把当前运行尺寸错误地当作未来 release 基线。成功 release 清除此记录。SCL 全输入/裁切等配置仍沿用原配置接口；本轮没有实现 Sensor 模式切换或修复预览比例计算策略。
- 本小步的计划会暂停整条 preview；当录像处于已准备、运行或失败待清理状态时返回 WOULD_BLOCK，保留当前状态和最新方向观测，不暂停共享源、不修改录像配置，也不永久阻断后续轮询。这是协调录像预热前的临时边界，不能解释为已实现 stopRecording 后自动换档；录像已停止但仍预热时也暂缓，下一步完整计划应纳入可重配的预热功能。
- 成功后只提交 m_preview_output，原运行状态由 pipeline 恢复；配置或启动失败时 pipeline 尝试恢复旧状态，camera 保留 prepared 及旧配置、记录错误并暂停自动重配。新增 retryPreviewReconfiguration，显式重试恢复旧配置及原运行，不是直接再次应用新目标；成功后按预览 SCL 运行申请同步 m_preview_running，并允许下一次轮询。
- stop、stopPreview、releasePreview 在存在待恢复计划时先尝试恢复，失败保留状态并返回；startPreview 拒绝待恢复状态且不清除 prepared。camera.deinit 经 stop 进入同一恢复流程。注意：当前 pipeline 恢复会重建并恢复原运行，随后 stop 才停流；永久底层故障时显式停止也可能返回错误，不保证强制无损清理。
- camera_lifecycle_test 调整原重建测试，检查未启动预览重配后不启动、对象不替换且无 init/deinit、运行状态恢复、SCL 部分配置失败恢复旧尺寸、停止/目标启动/旧启动失败的显式恢复与退出清理，以及录像运行/预热期间重配暂缓、录像释放后恢复调整。测试尚未编译执行。
- 修改 app/camera/camera.h/.cpp、tests/camera_lifecycle_test.cpp 和本规则。仅静态审查、git diff --check；未编译、未运行测试、未上板。之前第 21.14 节的 release/prepare 式尺寸调整已被本节替代；下一步仍需 Sensor 换档、实际输入比例计算、ISP/SCL/VENC 重配及录像预热协调，不宣称竖屏拉伸已解决。


### 23.9 仅预览场景的自适应 Sensor 换档计划（2026-12-15）

- 本轮扩展已有 camera 重配计划，不另建临时 feature。selectPreviewSensorMode 查询 Sensor 实际输出模式，按屏幕方向选择严格 16:9 或 9:16、30fps 的最大像素项；不使用 ROI 或简单交换模式宽高，找不到匹配项返回 UNSUPPORTED，保持原配置。当前仅实现自适应策略，锁定横拍/竖拍仍未开放。
- pollDisplayRotation 在计算预览目标前取得目标模式；只有模式（含有理数帧率）和输出尺寸均不变时才跳过重配，避免两个不同模式恰好得到同尺寸时漏掉换档。配置预检查及方向二次核对仍在停流前执行。
- 模式变化时计划 changes 调用具名 configurePreviewSource：在全部输入输出连接解除、节点已停止后，ISP deinit→Sensor set_mode→ISP init。Sensor HAL 对象、ISP HAL 对象及资源申请仍保留；Sensor adaptor 决定内部 VIF 重建，ISP 原 IQ/校准及 channel/device 由原 deinit/init 更新，避免使用旧模式的内部状态。失败由同一步 rollback 按旧模式重建；若原库或 adaptor 无法恢复则保留 pipeline 恢复失败记录，不能假报继续出流。
- buildPreviewOutputConfig 不再按固定 170:304 比例，而根据目标 Sensor 实际输出比例内接显示区域、满足 NV12/SCL 对齐。当前屏幕 170×320/320×170 下，严格 9:16/16:9 得到约 170×302/302×170；2像素对齐会产生小于对齐步长的舍入，不将整个横图压成竖向比例。初始 prepare 的旧默认尺寸尚未迁移，首次支持查询的轮询才应用新策略。
- input_ready 的 applyPreviewOutput 在设置 SCL 输出前读取重连后的真实输入媒体信息，核对其比例与选中 Sensor 输出比例一致；不一致（例如某 setting 的 ROI 与 OutSize 比例不同）拒绝并恢复旧链路，不按错误规格继续缩放。rollback 同样在旧输入就绪后恢复旧 SCL 配置，不要求在无输入时调用尺寸接口。
- 录像处于准备/运行/失败待清理状态时仍保持实际 Sensor 模式，本轮不纳入录像 feature 重配；预览输出若需变化则返回 WOULD_BLOCK，原录像和公共源不动。已停止但仍预热的录像也暂缓，后续必须继续实现预热重配置，不能将本小步当作满足 stopRecording 后自动换档的最终行为。当前 main 仍默认同时准备录像，因此仅预览换档须使用仅预览调用场景验证。
- camera_lifecycle_test 补充竖向 Sensor 模式和 SCL 随源模式返回的输入媒体信息，尺寸期望改为 302；检查竖向选最大模式、下游配置失败恢复旧 Sensor 模式、稳定方向不重复 ISP 初始化，以及既有对象/运行/失败恢复用例。测试尚未编译或运行，软件替身不能验证真实 IQ 线程、VIF/ISP 资源回收或 MI 绑定。
- 修改 app/camera/camera.h/.cpp、tests/camera_lifecycle_test.cpp 及本规则；仅静态审查与 git diff --check，未编译、未执行测试、未上板。下一步仍需录像预热的 VENC/SCL 配置重建和旧配置恢复，以及录像运行限制、stop 后协调和 main 新请求入口迁移。图像坐标朝向沿用已确认的 FB 映射，但竖向 Sensor 成像方向仍须板端核对。

- 本轮换档静态审查补充：恢复旧 SCL 配置不再执行新目标的 Sensor OutSize/ROI 比例限制，避免旧链路从未满足新限制时无法恢复。另发现尚未解决的连接失败契约缺口：pipeline 为失败 connect 保留待清理状态，而 Sensor/ISP 在 prepare_input 失败时已撤掉连接登记，随后 disconnect 会因缺记录拒绝，可能阻断旧模式回退。当前代码尚不可视为完整可恢复的换档实现；应先明确“失败且已清理”与“失败待清理”的表达，再修复并验证，不能吞掉所有 disconnect 错误来规避。


### 23.10 重配与普通连接的失败返回契约统一（2026-12-15）

- 普通 connect_inner 原先已将 connect_next 返回非零视为本次连接未保留并移除边；重配流程此前却把普通失败和抛异常都保留为待拆绑定，导致 Sensor/ISP 的 prepare_input 返回失败并撤回登记后，恢复又 disconnect 一个不存在的连接而阻断旧模式回退。
- 本轮按现有普通连接契约统一：connect_next 正常返回错误时，adaptor 必须不保留本次连接登记及下游绑定；重配标记 binding_active=false，但保留 HAL 逻辑边和申请集合供旧配置重连。不能把此状态误当作业务申请撤销，也不保证平台全部内部使能状态已经恢复；内部残留仍由 adaptor 在其配置/释放路径负责。
- connect_next 抛异常时完成状态不明，binding_active 保持待清理；恢复仍尝试断开，失败继续保留恢复记录。disconnect 普通错误或异常均不被吞掉，不将错误当作已断开。异常前已自行撤登记而又无法幂等清理的 adaptor 仍可能需要额外恢复适配，本轮不宣称所有异常路径都可成功恢复。
- hal_base_node.h 和 pipeline 接口注释写明契约。tests/pipeline_reconfiguration_test 的普通连接失败模拟撤销登记，且对不存在连接的 disconnect 返回错误，覆盖 Sensor/ISP 原先卡住的情况；另加部分绑定后抛异常用例，验证与普通错误不同的残留清理路径。已有多边失败、旧配置恢复和重试测试继续保留，均未编译执行。
- 修改 hal/hal_base_node.h、hal/hal_pipeline.h、hal/hal_pipeline_reconfiguration.cpp、tests/pipeline_reconfiguration_test.cpp 和本规则。第 23.9 节补充所述普通返回错误导致的恢复阻塞已在代码路径上修正，但未编译、未执行测试、未上板；仅静态审查和 git diff --check。camera/平台真实模式切换仍须验证，不宣称硬件恢复已通过。


### 23.11 预览与录像预热共同重配（2026-12-15）

- 本轮将已 prepare 且未运行的 recording 纳入 preview 的同一 pipeline 重配计划，不 release feature、不扣减申请、不替换 HAL 对象。selectPreviewSensorMode 只在录像运行或失败待清理时保持当前源，录像仅预热时可根据屏幕选择新模式；reconfigurePreview 的暂停保护同样不再整体拒绝健康的预热。
- appendRecordingReconfiguration 在停流前按目标 Sensor 模式、实际录像 SCL 能力和既有 VENC 查询的候选解析新录像参数。自动请求选新方向的最大项与建议码率，显式请求不交换宽高；方向冲突或候选不满足时直接返回错误，旧源、预览及预热不变。旧 recording_config 入口按显式尺寸/码率解释，不能为了旋转默默改写用户原参数。
- 计划声明 preview、recording 两个功能；遗漏其他共享申请者仍由 pipeline 拒绝。连接全部解除后，原 Sensor/ISP 换档步骤及录像 VENC deinit→set_config→init 步骤在同一次受控重配中执行。原 Sensor/ISP/VENC HAL 对象保留，平台内部资源由各自 deinit/init 管理；VENC 不因重新预热而 start，码流文件节点不打开新文件。
- 录像 SCL 通过 input_ready 阶段配置新尺寸，先检查重连后实际输入与目标 Sensor 及录像比例一致、帧率覆盖，再设置输出。失败逆序恢复旧编码器配置和公共源，旧输入就绪后恢复旧 SCL 配置；不将旧恢复配置再次套用新目标筛选规则。只在整份计划成功后提交 m_recording_config，m_recording_request 始终保留用户选择意图。
- m_recording_release_config 保存初次准备前 SCL 的恢复基线，成功释放时清除，重配成功提交的 cleanup 仍使用该基线。它与重配前的 SCL 快照、用户录像请求和已执行编码配置分开，不把当前编码尺寸当作未来释放的基线。
- 录像运行时仍不换档；stopRecording 本身只完成录像停止及收尾，下一次主控制轮询即可处理最新方向并更新预热，无需 releaseRecording。这样停止结果与后续重配结果分开。当前轮询仍要求 preview 已准备，纯录像无预览的自动方向调度尚未覆盖；main 默认具体配置入口也尚未迁移，不宣称所有入口均已自适应。
- 重配恢复未完成时，start/stopRecording 返回状态错误，不将重配错误写为录像自身失败；releaseRecording 先经显式重配恢复再释放。camera 的统一 stop/deinit 保留先恢复后清理语义，底层故障永久存在时仍可能需要用户重试或平台恢复。
- camera_lifecycle_test 新增竖向编码候选及可注入的编码配置失败，覆盖自动横竖预热切换、最大规格/码率、HAL对象保留、VENC内部资源重建但不启动、编码配置失败恢复旧Sensor和编码参数、不发布失败配置、显式恢复后重新调整、录像运行中不动公共源及stop后轮询更新。旧显式录像参数的方向冲突用例改为校验停流前拒绝。均未编译执行。
- 修改 app/camera/camera.h/.cpp、tests/camera_lifecycle_test.cpp 和本规则。仅静态检查和 git diff --check，未编译、未执行测试、未上板。后续仍须迁移 main、新录制准备时先协调屏幕方向、无预览调度及更多错误路径；308G高竖向编码规格仍受既有2160高度限制，首版竖向候选最大1080×1920，不能默认承诺1728×3072录像。

- 本轮审查补充：旧具体参数入口在 Sensor 模式未变时保留已经接受的配置，不强制候选表重新筛选；实际 Sensor 模式变化时仍校验方向和候选。模式及编码参数均未变时不重复 deinit/init VENC，但该节点仍在参与计划范围中，以维持共享申请保护和绑定恢复。
- 现有 SDK 清理风险：bsp/308g/venc.cpp 的 release_channel 复用原 sv_venc::destroy_chn，原实现忽略 MI_VENC_DestroyChn 返回后清创建标志；销毁失败可能留下旧通道且丢失重试信息。本轮没有修改原库或另写销毁流程，因此公共源/预热切换的硬件恢复仍有此限制，严重故障可能需要进程重启或平台恢复，不能宣称所有销毁失败均可重试成功。


### 23.12 首次录像准备前方向协调及 main 请求迁移（2026-12-15）

- main 改用 recording_request 默认自动最大尺寸、建议码率，仍只调用 camera 业务接口，链路与方向判断不进入 main。旧 recording_config 入口保留兼容，本节新行为属于新请求入口。
- 新入口在任何公共源调整前调用 validate_recording_request 校验请求格式，再由 prepareRecordingSource 查询真实屏幕方向、Sensor 输出模式和 VENC 候选。显式尺寸与屏幕方向冲突返回 INVALID_ARGUMENT，列表外/格式或帧率不匹配返回 UNSUPPORTED，均不先改变预览。实际录像 SCL 能力仍在资源准备回调取得后再次筛选，预检查不冒充整条链路资源预留。
- select_adaptive_sensor_mode 为共用纯函数：按严格16:9/9:16选择覆盖请求帧率的最大实际输出模式，同尺寸优先较低的可用帧率，拒绝ROI伪输出和简单交换宽高。预览轮询和首次录像准备共用此函数。方向无法查询时以当前源方向（无源时首版横向默认）处理；读取暂时失败不伪装为默认方向。
- 有已准备预览时，先记录原 Sensor 模式及实际预览输出配置，再通过现有重配计划协调目标公共源与预览，保持原运行状态；之后才申请录像资源。无预览且无公共源时，目标模式直接传给 prepareRecordingResources，在第一次 Sensor init 前选择，支持独立竖屏录像，不为录像创建预览。若已有非预览公共源且需要改变模式，本轮返回 RESOURCE_BUSY，不自行停止其他功能。
- 首次准备改变预览后，后续录像准备返回错误或抛异常，pipeline 先撤回本次录像申请，camera 恢复旧具体编码配置，再按 snapshot 尝试恢复原预览源及尺寸。成功后删除快照；录像清理或公共源恢复失败时保留快照和日志，新的请求禁止继续。业务准备成功后才发布请求/配置并清快照。
- 为避免恢复条件被提前销毁，快照待恢复时 releasePreview、startPreview 和自动轮询拒绝操作；调用方先 releaseRecording 清理失败申请并恢复原源，或在 pipeline 待恢复时显式 retryPreviewReconfiguration。deinit 即使录像清理失败也不能删除恢复依赖的预览；原对象和快照保留供之后重试。释放录像完成后再恢复快照，不把录像资源清理成功等同于源恢复成功。
- resolveRecordingRequest 仍在资源准备内重新读取屏幕/源及实际 SCL 能力，若准备期间方向变化导致不一致则准备失败并走回退；本轮不保证屏幕在整个硬件操作期间不再变化，后续轮询按最新状态协调。startRecording 仍不承担 Sensor 模式和录像规格选择。
- 新增/调整测试覆盖：格式校验、显式方向冲突和列表外不改变原预览、首次竖屏准备、独立竖屏录像、资源准备失败恢复原模式/尺寸、清理失败时不能先释放预览、deinit失败后再次清理恢复、真实输出比例和有理数帧率的模式选择。测试未编译执行。
- 修改 app/main.cpp、app/camera/camera.h/.cpp、app/camera/sensor_mode_selection.h、app/camera/recording_selection.h/.cpp、tests/camera_lifecycle_test.cpp、tests/recording_selection_test.cpp 及本规则。仅静态审查及 git diff --check，未编译、未运行测试、未上板。下一步应先由用户 Docker 编译和验证横竖首次启动、预览+录像、stop后重新预热、失败清理及Ctrl+C；录像无预览时运行后的屏幕变化自动轮询调度仍未接入。


### 23.13 Sensor 正常换档保留 VIF/Sensor 实例（2026-12-15）

- 用户确认逐步采用参考项目的保留 ISP/IQ 方向。本轮先修改 Sensor 正常换档路径：sigma_308_sensor 保留 HAL 和内部 sv_vif、group、Sensor 实例，复用原 sv_vif::set_resolution/set_fps；不修改原 sv_element。当前 camera 仍会重建 ISP，本步不能宣称偏色或全部停顿已消除。
- BSP 新增 configure_stopped_vif：要求旧连接已解除、输出未使能；复用 set_resolution 后通过原公开 init 再次检查 VIF 初始化返回值（原换档接口忽略内部 init_vif 返回），设置帧率并核对实际 MI_SNR 模式/输出尺寸/FPS、VIF FPS 缓存、VIF group/device 启用状态。端口媒体信息按当前 ROI 显式刷新及设置 FPS，HAL 模式继续采用 OutputSize；不将两者混淆。
- 在正常成功路径仍需短暂重建 VIF device 属性，但不析构 VIF/group/Sensor 对象，也不调用 get_instance 重建。HAL m_resolution_index/m_fps 仅检查成功后提交；调用期间实例状态锁、已停止、无逻辑连接/实际连接、无额外 VIF持有者等约束保持不变。没有启动业务输出，也不修改下游节点。
- 第一轮静态审查发现：原 sv_sensor::set_resolution 先 Disable Sensor，再设置档位；SetRes 失败时实际编号可能仍为旧值，但 Sensor 已关闭。若恢复时只重复 sv_vif::set_resolution(旧编号)，原接口会因编号相同跳过，GetCurRes/GetFps/GetDevStatus 又不能证明 Sensor 已开启，可能误报恢复成功。因此原位尝试失败后不重复该接口恢复，而是释放失败 VIF，再按旧配置 init_inner 重建旧源兜底；恢复失败保留 m_mode_uncertain，拒绝启动/连接/模式和媒体查询。
- 这是一种“正常原位切换、故障重建恢复”的实现；原库析构 SDK 失败未透传、外部直接占用硬件等边界仍存在。不能将 SDK 返回及元数据核对等同于实测出帧，也不能保证所有失败都能原地恢复，严重故障仍可能需要进程/平台恢复。set_fps 提前返回或缓存不一致时直接判失败，禁止接受实际帧率未确认的结果。
- 修改 bsp/308g/sensor_modes.h/.cpp、hal_adaptor/sigma/sigma_308_sensor.cpp 和本规则。未修改 main 或用户屏蔽的录像启动代码；未编译、未执行测试、未上板，仅静态审查和 git diff --check。
- 后续板端验证：横竖30fps反复切换时不再出现正常换档的 Sensor/group 析构和新建日志；模式/端口宽高与FPS正确；同模式设置不重建；运行/连接未解除仍拒绝；换档失败的旧源重建与失败拒绝策略。下一步再移除 camera 的 ISP deinit/init、明确模式相关校准执行时机，并增加FB首帧日志；这些尚未实现。


### 23.14 换档保留 ISP 通道与 IQ，只重做输入相关校正（2026-12-15）

- 用户确认沿用参考项目保留 ISP 的方向。configurePreviewSource 去掉 ISP deinit/init，只调用 Sensor set_mode；Sensor/ISP HAL 对象、ISP内部通道与已加载IQ保持，输入/输出媒体登记在原重连流程更新。不修改原 sv_element，不包含或链接另一应用的代码。第23.9/23.11中换档重建ISP的阶段实现由本节替代。
- sigma_308_endpoint 增加平台私有 complete_input_binding，默认成功；Sensor start 在实际 sv_vif::connect_next 完成、原输入端口已登记之后调用。调用前确保原VIF恢复出流，包括失败后保留同一绑定的重试；不在 prepare_input 阶段同步等待参数，也不在 ISP start 中等待上游，以免启动顺序相互等待。
- sigma_308_isp 在 prepare_input 时记录已加载IQ的输入需要重校正；实际绑定完成后调用已有 recalibrate_shading，同步更新模式相关Shading/ALSC，然后按当前输入帧率更新曝光时间范围。原校正接口与IQ加载共用锁，不重新LoadBin、不调用initISP，不重置其他已接受效果设置。首次IQ未加载时仍沿用原异步加载和完整校准流程。
- 只有校正及曝光范围设置成功才清待校正标志；失败反馈Sensor启动错误，停止源并保留实际绑定，交由pipeline既有回退流程清理、恢复旧模式再重连重校正。直接重试同一已绑定输入也不跳过失败校正。release_input/deinit清除旧输入校正标志，新输入登记重新判断，不将已有绑定等同于校正完成。
- 校正时VIF已经使能、可能有图像到达FB；本轮未增加屏蔽早期帧、固定丢帧或AE/AWB稳定等待，不能保证完全没有换档初期的画质变化。首次加载仍有异步过渡，原IQ加载完成标志及校正SDK错误检查也沿用公共库的边界。实际重新启用输出失败未由原graph完整透传的限制仍存在。
- camera_lifecycle_test增加反复模式切换期间无ISP init/deinit事件断言；此测试只证明camera编排，不模拟实际校准接口及线程。两轮静态审查检查实际绑定时机、校正锁、失败重试及曝光范围；未编译、未运行测试、未上板。下一步板端应检查切换不再出现MI_ISP_CreateChannel/AE初始化及IQ重新加载日志，而出现 retained channel shading recalibration result=0，核对偏色、曝光、失败回退及反复切换。
- 修改 app/camera/camera.cpp、hal_adaptor/sigma/sigma_308_endpoint.h、sigma_308_isp.h/.cpp、sigma_308_sensor.cpp、tests/camera_lifecycle_test.cpp 和本规则。main及用户屏蔽录像启动的内容未修改；仅静态检查与git diff --check。用户提出的FB断流恢复首帧日志仍待下一小步实现，不将本次改动描述为已经精确测得或消除切换停顿。


### 23.15 FB 断流后恢复首帧日志（2026-12-15）

- 用户要求记录切换 setting 断流后的首帧。本轮利用 FB 既有 stop/start 生命周期作为通知，不增加 HAL 调试接口或 App→BSP依赖；因此所有真实 FB stop/start 都会记录，包括重配失败恢复，不能把编号简单当作 Sensor 模式切换次数。首次start不输出恢复首帧，最终stop无后续恢复日志是正常行为。
- FB stop 原先正在接收时递增 recovery 编号、保存 steady_clock 起点，打印 stage=stopped；下一次start记录首个成功入队的有效图像 stage=first_received，以及首个 display 成功（写显存和FBIOPAN_DISPLAY成功）的 stage=first_submitted。每阶段每次恢复只打印一次，显示失败后继续等待首个成功提交，不将收到帧等同于显示成功。
- 日志包含 recovery、stage、mono_ms、since_fb_stop_ms 和当前宽高。Sensor stop_inner 在实际停止前另打印 stop_begin mono_ms、mode和fps；同进程同一steady_clock可相减计算源停流开始到FB恢复的总耗时。FB内部elapsed从FB stop算起，比源停流起点晚，不能直接将其当作全部换档时间；单调时钟不受系统校时影响。
- 所有FB trace字段由队列mutex保护，stop清本次首帧标志，不把排空旧队列算成恢复；显示线程取出帧时保存恢复编号，提交后再核对编号和接收状态。start线程创建失败保留恢复编号和起点供重试。生命周期仍要求外部串行控制，不能把这把队列锁描述为任意并发init/deinit安全保证。
- first_submitted仅表示提交完成，不代表面板已扫描显示完毕，也不保证该帧已满足AE/AWB收敛条件。串口打印本身会带来少量测量开销；本轮不改变队列、图像转换、停流/恢复顺序、IQ或丢帧策略。
- 修改 bsp/308g/linux_fb.h/.cpp、hal_adaptor/sigma/sigma_308_sensor.cpp 及本规则；两轮只读静态审查、git diff --check，未编译、未执行测试、未上板。后续用户Docker编译并采集横竖切换的stop_begin/stopped/first_received/first_submitted，以实际日志量化恢复耗时。main及用户屏蔽的录像启动未修改。


### 23.16 重配分阶段毫秒计时（2026-12-15）

- 用户根据首帧日志要求继续细分耗时。新增 utils/reconfiguration_timing.h，使用 steady_clock 输出 phase、begin/end、mono_ms、elapsed_ms、completed 和 status；与 FB 首帧日志可按单调时间关联。正常错误返回仍记录实际结果；异常离开作用域时 completed=0，此时 status 不可视为成功。
- pipeline 记录实际重配总计、停节点、解绑、重连（包含输入就绪配置）、恢复启动和失败回退。camera 记录 Sensor set_mode、录像编码器整体及 deinit/set_config/init 三阶段；ISP 记录保留通道后的输入校正整体和 recalibrate_shading。恢复旧配置复用同样计时，结合 rollback 的 begin/end 判断，不将回退误算成正常成功重配。
- 这些阶段存在嵌套：恢复启动包含真实硬件绑定和 ISP 校正，不能把全部 elapsed_ms 直接相加。pipeline_total 从校验通过后算起，失败时包含自动回退；并非屏幕冻结时间，实际首帧仍结合 FB first_received/first_submitted 判断。日志打印自身也会增加控制路径耗时。
- 不调整停启、绑定、IQ、队列或录像策略，不修改 main 中屏蔽的录像启动代码，不修改原 sv_element。修改 app/camera/camera.cpp、hal/hal_pipeline_reconfiguration.cpp、hal_adaptor/sigma/sigma_308_isp.cpp，新增 utils/reconfiguration_timing.h，并更新本规则；仅静态检查与 git diff --check，未编译、未执行测试、未上板。


### 24. 独立日志系统：已确认配置与依赖准备（2026-12-15）

- 用户确认 sv_hal 基于 spdlog 设计独立日志系统；日志保存在 `/userdata/log`，最多三个文件（包括当前文件），每个文件上限按 1 MiB（1,048,576 字节）设计。使用 spdlog 轮换时对应两个历史文件和一个当前文件，不能将 max_files=3 误认为总共三个文件。严格大小上限还须在日志封装中限制单条格式化后记录长度，当前尚未实现。
- 用户要求在 sv_hal 内保存 spdlog 副本。本轮将官方 v1.12.0 完整 include 目录、spdlog LICENSE 和内置 fmt 许可证保存到 third_party/spdlog；上游头文件未经修改，来源和归档 SHA-256 记录于 README.sv_hal.md。后续日志模块使用该本地依赖，接入时核对同进程 spdlog/fmt 版本、编译选项及符号兼容性。
- 当前仅完成依赖准备，尚未接入构建、实现独立日志系统或替换现有日志，不将存储限制描述为已生效。异步队列、溢出策略、存储失败处理、级别和生命周期等细节仍需逐项敲定。


### 24.1 独立日志模块第一步：接口、异步输出和构建接入（2026-12-15）

- 用户确认默认策略：1024条有界队列，满时覆盖最旧记录并统计；单条最多4KiB，超长标记截断；文件默认info、串口默认off且级别可调整；后台写入失败保留错误状态，不在业务线程同步重试；正常退出排空队列。按小步先实现模块，再接入main/迁移日志，最后做平台验证，不同时替换整个公共库日志系统。
- 实现步骤及文件：先新增tests/logging_test.cpp行为用例，再新增utils/logging.h/.cpp，最后接入CMakeLists.txt及上级hal_demo2.mk并做静态审查。依全局规则未编译或执行测试，未完成运行意义的测试先失败再通过验证。未新增独立总结文档，已确认约束和本步范围统一记录于本文。
- 对外接口位于sv_log命名空间，提供initialize、enabled、set_levels、write、get_statistics、shutdown；SV_LOG_TRACE/DEBUG/INFO/WARN/ERROR/CRITICAL使用printf格式和模块名。宏在禁用级别时不计算参数，公共头不暴露spdlog。源码位置、毫秒时间、生产线程id和模块名在生产线程组成完整记录后复制到异步队列，避免source_loc临时字符串悬空。格式化及队列操作仍有分配和锁开销，不承诺硬实时或零等待，不允许从信号处理函数调用。
- 完整记录含前缀、截断标记和换行限制为4096字节；超过后截断并计数。固定单文件1,048,576字节，max_files=2，产生sv_hal.log、sv_hal.1.log、sv_hal.2.log。重新初始化追加当前文件，下一条超限时轮换。初始化拒绝已有受管文件不是普通文件或超过上限的情况，避免静默删除旧日志；仅管理这三个约定名称，不删除目录中的其他文件。按一进程一套文件使用，不支持多个进程同时写同一套轮换文件。
- 独立持有async_logger和一个工作线程的thread_pool，使用overrun_oldest；不调用全局set_default_logger/init_thread_pool/shutdown。ring预分配1024项，每项消息另有动态存储，接近满队列且消息接近4KiB时仅正文副本约4MiB，另有队列和线程等开销；不是固定1024字节或零分配实现。
- 后台每条记录写入后fflush，不额外向队列发送flush项，因此overwritten_records对应日志记录。fflush不等同fsync，不保证断电持久性。慢文件或开启的慢串口可占用后台线程并导致覆盖；业务写入不等待队列空位。文件/串口输出出错后停用对应输出，保存errors/last_error，不递归打印、不回退串口；重新initialize前须shutdown。默认off的串口不执行fflush(stdout)，避免间接刷新其他模块同步日志。
- 生命周期控制与短时状态锁分开。shutdown等待在途日志入队后移出服务，后续写入忽略，再在不持状态锁时排空队列并join后台线程，最后刷新并保存统计。shutdown返回output_error表示本次会话曾出错；重复shutdown返回ok但仍可查询旧统计，不把二次返回ok视作历史日志完整。正常停止仍可能等待慢IO，调用方应先结束业务线程；崩溃/SIGKILL不保证排空。生产接口不会自动接管sv_element或SDK日志。
- CMake独立sv_hal_logging静态目标链接本地header-only spdlog，SDK由既有utils扫描编译logging.cpp并将本地spdlog include放在公共路径之前。未更改上游源码、main.cpp、utils/log.h或现有日志调用；本步构建已准备，但板端原日志尚不会自动进入新文件。第三方README同步当前接入状态。
- logging_test覆盖级别过滤/禁用参数不求值、退出排空、重启追加、并发生产及关闭竞争/关闭后拒绝写入、超长记录、三文件轮换、初始化失败重试、运行中存储失败、串口写入失败不影响文件、慢串口下队列覆盖；使用临时目录和真实spdlog/文件系统，满队列用受控管道阻塞后台输出。测试尚未编译/执行，Docker和板端验证仍由用户进行，不把静态审查描述为运行通过。

- 首轮静态审查发现上游stdout_sink在Linux忽略fwrite/fflush返回值，不能靠外层异常捕获识别串口写失败；本地实现checked_stdout_sink检查返回值，再由guarded_sink统一停用和保存错误，未修改第三方源文件。增加/dev/full模拟console写失败用例，仍未执行。


### 24.2 应用生命周期接入及本地日志迁移（2026-12-15）

- 用户确认继续第二步。main在创建日志线程前安装仅置位的SIGINT/SIGTERM处理函数，然后initialize日志。原camera准备/运行/清理放入具名run_camera_application，factory和camera析构完成或尝试完成后才shutdown日志；捕获业务异常并记录critical。日志初始化/运行失败不主动中断相机，结束后用进程退出状态反馈；不回退串口，保留get_statistics查询接口。原有硬件清理失败边界未被日志接入消除。
- 默认文件info、串口off；camera模式变化、源停流起点及FB恢复首帧保留info，重配详细计时成功为debug，错误/异常退出为warn。业务错误使用error，恢复失败不再被debug过滤。未增加命令行/配置文件，当前可通过sv_log配置和set_levels调整级别。
- app、test/sigma adaptor、本地308G BSP（含独立维护的IQ、校准及RGB代码）及test BSP日志改为SV_LOG_*并标明模块。不修改、不拦截原sv_element/SDK的日志，其内部仍可能同步输出串口，不能将本轮描述为进程全部日志均已异步。原校准数据fprintf及fopen/fclose/sprintf语句保持，仍可能写/tmp校准数据文件；它们不属于日志轮换文件。
- utils/log.h移除全局LOGD定义，改用独立前缀SV_CHECK_AND_RETURN、SV_PTR_NULL_CHECK及SV_RETURN_STATUS_IF_ERROR；最后一个替代本地PRINT_ERRRET_INT调用，保留一次求值和原int32状态返回，不改公共头中的原宏。详计时头不再直接printf，各受影响CMake测试链接sv_hal_logging。用户屏蔽的startRecording仍保持注释，准备录像逻辑不变，运行文案改为Camera running避免误报录像已开始。
- 在logging_test补充错误辅助宏返回值/求值次数、默认info过滤成功详细计时及debug启用用例。静态比对18个cpp去除日志/include后的token与原版一致，校准数据文件写入语句逐行核对未改；这是静态范围检查，不替代编译和上板。迁移审查发现校准before/after两条既有日志含4个%d却只有3个参数，修正为3个，避免debug启用时读取不存在的参数。
- 本轮仍未编译、未运行测试或上板；git diff --check及只读审查后由用户Docker编译。板端应核对/userdata/log的info日志、重复启动追加、三文件轮换、SIGINT/SIGTERM退出、首帧时间，以及原公共库串口残留；详细debug与存储/队列异常测试另行验证，不宣称切换性能已验证。


## 25. 外部控制入口与可选 Web 模块：已确认设计约束

确认日期：2026-12-15。以下是后续实现必须遵守的边界；控制入口的当前实现见第25.1节，Web服务尚未实现。

- 首版允许将 Web 服务集成进 `prog_hal_demo2` 同一进程，但须作为可选、独立模块，便于移除、替换或后续拆分。是否同进程不改变模块职责，不能为接入网页将 HTTP 服务放入 HAL。
- Web、UVC 控制请求、HID、IPC 等通信方式由 app 层各自的协议适配模块处理；协议解析、报文编号、HTTP 路径、JSON 和网络库类型留在对应模块内部。HAL 不定义这些协议，camera、pipeline、HAL adaptor 和 BSP 不依赖 Web 模块。
- app 层提供协议无关的相机业务控制接口，表达准备录像、启停预览、设置参数、查询状态等实际能力。各协议模块依赖此接口，不直接操作 pipeline、节点或 BSP；公共业务参数、状态和结果不携带 HTTP/JSON 类型。按实际需求逐步扩展，不预先穷举未来全部命令。
- 请求交给相机控制线程串行执行，与自动横竖屏调整协调。协议线程提交请求，不直接并发调用 camera；命令队列须有容量上限，区分请求已接收和操作已完成，明确反馈执行结果。状态查询通过控制层提供的快照，不让协议线程无保护读取 camera 内部状态。
- Web 不拥有 camera，不自行创建相机控制线程。`main` 负责创建对象、注入业务控制接口及组合启停；协议模块停止时不得顺带释放相机资源。多个控制入口可以复用同一套业务接口和调度机制。
- Web 使用独立目录和构建目标，通过构建选项启用。关闭 Web 时不编译其源码、不链接其网络依赖、不部署网页资源；camera/HAL 源码无需修改，应用仍能通过其他入口工作。具体目录、库选型和接口名称在实现阶段确定。
- 应用退出先停止 Web 等外部入口接收请求，处理在途请求及协议线程退出，再结束相机控制、停止并释放相机资源，最后关闭日志。不能让待处理回调访问已析构的 camera；队列中未完成请求的结束规则须在实现时明确。
- UVC 控制请求可以接入公共控制接口；视频流等数据传输使用独立数据通道，不放入控制命令队列。
- 将 Web 移除或换成另一种控制入口，主要涉及构建和 `main` 的组合；将 Web 搬到独立进程则需要新增 IPC 适配，不能宣称无需适配即可跨进程。设计应允许保留网页、HTTP 逻辑和相机业务接口，通过适配连接两端。
- 开发按小步推进：先实现协议无关的相机业务控制入口及调度，再接入可选 Web 模块；当前仅确认并记录上述边界，未确定 HTTP 库、端口、完整命令集合或网页布局。


### 25.1 协议无关的相机控制入口与主线程调度（2026-12-15）

- 用户确认第一步采用app/control：camera_control最初作为协议模块依赖的业务接口（后按第27节收为App内部接口），camera_controller引用既有camera并在构造线程执行操作。命令覆盖预览/录像四阶段及重配恢复；录像准备按值保存recording_request。没有HTTP/JSON/网络依赖，没有新建相机线程，不拥有或销毁camera资源。
- submit可由协议线程调用，固定32条等待队列，满时queue_full拒绝且不生成编号；成功返回递增编号仅表示已接收。query返回queued/executing/completed/cancelled，只有completed包含真实camera返回码。等待超时、客户端断开和未查询不会取消命令；调用方不能因超时自动重发有副作用操作。
- 结果表固定64条槽位，只复用空槽或终态槽位，不覆盖等待或执行项；编号不重用，溢出后拒绝。query空值表示编号无效或终态已过期，不保证无限期查询。编号仅在本controller生命周期内唯一；进程重启后的请求编号不能当作旧请求结果。多种协议共同使用同一个controller实例，不各建一套控制队列。
- camera增加getStatus及camera_status，公开现有准备/运行/失败标志、清理及恢复状态，查询当前Sensor模式和预览SCL输出。不存在/查询失败时不伪造有效宽高，分别反馈查询状态；这些控制标志不承诺已经验证硬件出帧或录像文件完整。getStatus仍只允许相机控制线程串行调用，不因此宣称camera本身新增任意并发查询能力。
- controller在构造、每次命令和旋转轮询结束后发布带revision的状态快照；执行期间active_request或polling_rotation表示忙，camera字段可能是前次快照。快照查询失败保留上次相机字段并设置state_query_status。协议线程只查副本，不在查询时直接访问camera、pipeline或硬件。revision计相机快照发布次数，不计每次队列变化。
- process_one只在构造线程执行，每次最多处理一条，错误线程调用不执行；自动旋转同线程通过poll_display_rotation处理，无预览时跳过。控制器不持队列锁执行camera/设备查询，避免操作硬件期间阻塞提交及快照查询。已有相机错误码和状态检查继续负责业务合法性，不在controller按按钮状态猜测成功。
- close拒绝后续请求，将尚未执行的项标记cancelled；已经执行的操作继续完成并保留结果，不中途打断硬件。close本身不等待正在执行的操作、不释放camera；销毁前调用方仍须停止外部访问并等待控制执行结束。生命周期不是共享指针替代品，后续Web停止必须协调协议回调结束。
- main保留原准备预览/录像、启动预览及已注释startRecording的流程；准备结束后建立controller，主循环按原100ms间隔每次执行最多一条命令再轮询旋转，退出先close再沿用camera.stop/deinit。当前没有协议生产者，不能据此声称网页已经可用。下一步才接入可选Web服务及HTTP库/端口/网页设计。
- 新增app/camera/camera_status.h、app/control/camera_control.h、camera_controller.h/.cpp和tests/camera_controller_test.cpp；修改camera.h/.cpp、main.cpp、CMakeLists.txt及本规则。测试用真实camera配合不支持设备的factory验证入队与执行失败分离、非控制线程拒绝执行、队列满、结果过期、关闭取消和执行中关闭；既有camera_lifecycle_test继续负责真实功能编排路径。
- 按用户规则未编译、未执行测试、未上板。仅做静态审查和git diff --check，不能宣称并发、错误恢复或板端响应已通过运行验证。


### 25.2 可选 Web 服务与最小调试页面（2026-12-15）

- 用户确认采用cpp-httplib、默认8080及最小操作页面。引入官方v0.18.3的httplib.h和MIT LICENSE到third_party/cpp-httplib，README记录来源归档及SHA-256，上游文件不修改。仅app/web使用，未启用TLS/压缩库，不向camera/HAL传播HTTP依赖。
- Web默认关闭：CMake的SV_HAL_ENABLE_WEB=ON建立独立sv_hal_web目标，SDK Make使用SV_HAL_ENABLE_WEB=1。两者先从通用app递归扫描排除app/web，再按开关加入；关闭后不编译Web源码、不添加HTTP库头文件路径，网页常量也不进入应用。SDK Make由原编译体系合并对象，不改变其静态链接流程。
- 默认绑定0.0.0.0:8080；main可读取SV_HAL_WEB_BIND/SV_HAL_WEB_PORT环境变量，非法配置或监听启动失败记录错误但不停止相机。测试允许web_config.port=0取得空闲端口，生产环境变量端口限1～65535。开启Web后保留原相机启动流程及已注释的startRecording，不改变录像预热。
- 网页HTML/CSS/JS保存在app/web/web_page.h并随可选模块编译，浏览器访问根路径，无外部CDN及独立网页部署。页面提供预览/录像四阶段、重配恢复、业务状态及错误码，录像准备先用默认自动尺寸/推荐码率，不提供未实现的尺寸候选查询或视频传输。状态与请求结果每500ms串行轮询，操作已接收与执行结果分开；请求超时不自动重发，结果过期提示无法确认，有限保留40条页面事件。
- API：GET /api/status取快照；POST /api/commands只接受一个application/x-www-form-urlencoded的operation字段；GET /api/requests/<id>?session=<session>查询结果。请求编号/版本号用JSON字符串避免JavaScript整数精度丢失；输出只含受控字段、数字、布尔及枚举，不把任意输入拼入JSON，不新增通用JSON依赖。
- 每次Web启动生成新会话字符串，POST须带X-SV-HAL-Session，查询结果须带session，避免重启后旧编号误匹配。页面检测会话变化丢弃旧请求跟踪，提交期间会话变化也不查询新会话中的同号请求。不配置跨域访问。会话用于请求关联及阻止无会话头的浏览器提交，不是用户身份认证；当前是局域网开发调试HTTP入口，没有账号认证和HTTPS。cpp-httplib的Server构造按上游行为忽略进程SIGPIPE，现有SIGINT/SIGTERM处理不变；关闭Web构建不引入该行为。
- 成功提交202仅表示已接收，队列满429，控制入口关闭503，未知命令/参数400，会话不匹配409，未知或过期结果404；执行失败仍以结果响应中的camera_status反馈，不能将HTTP200理解为硬件操作成功。第一版不接受录像size等额外参数，避免静默忽略业务设置。
- 一个HTTP任务线程、最多8条等待连接任务，监听线程独立；读写超时2秒、单连接处理一次请求、请求体/URI各1024字节、单行header4096字节。采用poll避免select的FD编号限制；本地socket选项只设置SO_REUSEADDR，不启用上游默认SO_REUSEPORT，避免重复进程分摊同一控制端口。HTTP回调最初只调用camera_control的submit/query/snapshot（现统一经第27节App入口），不等相机执行、不直接访问camera/节点。超出连接队列时上游可能直接断开连接，不承诺一定返回429；429专指业务队列满。超时是单次读写等待，不承诺任意慢客户端下固定总停机时长。
- stop先关闭Web接收标志并停止监听，再join监听及HTTP任务线程，之后main关闭controller、取消尚未执行命令并清理camera。正常作用域与异常展开均保证Web先析构；Web没有相机所有权。固定版本Server stop仅清运行态socket，本地派生owned_server补充绑定后线程未启动或异常离开的socket清理，监听失败正常返回时避免重复关闭旧fd；不修改上游实现。
- 新增tests/web_server_test.cpp：真实回环HTTP验证页面/快照、命令映射、提交与结果分离、会话/参数/重复参数/过大请求拒绝、队列满反馈、编号溢出、端口占用、停止重启及会话变化；协议边界用camera_control替身，真实camera命令执行继续由controller/camera生命周期测试覆盖。当前仅静态审查、JS语法检查和git diff --check，未编译、未执行HTTP/C++测试、未上板，不能宣称网页或切换性能已验证。


### 25.3 Web优化第一步：业务状态与逐项操作提示（2026-12-15）

- 用户确认分步优化：先补全业务状态/操作可用性，再完善页面布局及交互，最后增加支持列表与参数设置。本轮仅实现第一阶段，并给现有按钮显示禁用原因；未增加录像尺寸选项或改变四阶段控制。
- HAL pipeline新增只读get_feature_status，返回feature是否存在、准备/运行/失败状态、残留运行申请及清理状态。它只查询既有管理记录，不操作硬件；不存在和准备失败后仍待清理必须区分，不能依据camera的prepared布尔或某个节点引用数猜测所有资源已清理。原sv_element及资源生命周期实现未修改。
- camera::getStatus合并实际feature记录和既有业务标志，补充preview/recording资源保留、运行申请残留、清理需要及恢复基础条件；失败后prepared=false仍可报告残留资源。运行标志取pipeline管理状态，不承诺硬件出帧；runtime_active表示尚有运行申请，不等同完整功能正常运行。
- app/control/camera_availability.h根据快照生成每项操作的enabled及availability_reason枚举，不包含HTTP或中文文案。controller::query_status在锁内生成同一份副本的提示，使提交、执行、自动旋转及关闭后的忙状态立即生效，不仅跟踪当前页面请求。状态查询异常时后续控制线程轮询重新尝试发布，避免永久停留于失败快照。
- 未准备只开放准备；健康已准备未运行开放启动/释放；运行时开放停止，普通释放提示先停止。失败或部分停止时保留停止残留运行申请和释放清理入口；首次录像准备的源恢复快照未处理时，禁止释放预览，并保留释放录像。pipeline任一feature未清理/运行失败都会阻止prepare和start，对预览/录像交叉影响一并提示。重配待恢复、自动调整阻断及无待恢复任务分别处理。
- 操作提示只是当前状态下可尝试的操作，不是参数校验、平台能力/资源预留或操作成功保证，不代替camera/pipeline执行时检查。submit原语义保持，其他协议可以按需查询提示；不能为了网页按钮禁用改变原接口的幂等和清理语义。
- /api/status新增operations对象，逐项输出enabled/reason及资源/清理状态。HTTP层只转换业务枚举和固定字段名，Web层将原因翻译为可见中文；禁用原因同时显示在按钮下方及title，其他客户端操作和自动旋转也按服务端提示禁用。
- 页面初始、网络断开、状态缺失/过旧、正在提交或等待本页请求结果时禁用操作；快照新鲜度上限2秒，从HTTP请求开始计时。完成结果可能晚于之前取到的状态，因此收到终态后再次查询状态，再恢复按钮，避免短暂使用操作前快照。刷新/查询始终可用，超时及结果过期不自动重发命令。
- 新增tests/camera_availability_test.cpp与tests/web_page_test.js；扩展pipeline_resource_test、camera_lifecycle_test、camera_controller_test和web_server_test，覆盖残留资源、跨功能失败阻断、执行/关闭/队列忙、恢复提示和HTTP字段。前端Node测试直接执行页面内嵌JS，模拟DOM及HTTP响应，不启动设备服务；已观察旧实现因未准备仍能启动而失败，修改后按钮/状态刷新行为测试通过。
- 本轮执行Node行为测试、JS语法检查、静态审查和git diff --check；遵守用户规则未编译、未执行C++/HTTP测试或上板。后续用户Docker编译并验证真实准备/启停/失败清理、多个页面控制、横竖屏重配及断线后按钮状态；本阶段不宣称这些硬件路径已经验证。


### 25.4 Web优化第二步：状态布局与操作进度（2026-12-16）

- 沿用已确认的第二阶段范围：页面划分相机概况、预览/录像独立状态卡片、最近操作、恢复与诊断。保持四阶段按钮和服务端操作提示，未新增业务命令或参数设置。主界面显示实际尺寸、帧率及bit/s码率；原始查询/清理/恢复状态码放入可展开的详细状态。
- 最近操作单独展示正在提交、已接收等待执行、正在执行、成功、失败、取消和结果无法确认；有限文本事件记录仍保留。网络异常不抹去之前的设备字段，页面明确说明其为上次显示内容并禁用操作；状态过期、其他客户端执行、方向调整及控制关闭有独立提示。继续遵守断线/超时不自动重发命令、结果完成后重新读取状态再启用按钮。
- 失败清理状态优先于正常运行/准备状态展示，保留按钮下方可见原因。增加移动端单列布局、焦点样式、状态提示及可访问性标签；不引入外部资源和网络依赖，不改变HTTP接口、camera/HAL或可选Web构建边界。
- 修改app/web/web_page.h、tests/web_page_test.js及本规则；Node行为测试覆盖独立功能状态、实际配置、异常清理、断线保留旧内容、状态过期和请求执行进度，既有按钮及完成后刷新用例继续通过。仅执行前端行为/语法检查及git diff --check，未编译、未运行C++/HTTP测试、未上板，也未验证实际浏览器布局。下一步仍是支持列表查询及参数设置，另行细化实现。


### 25.5 录像能力查询第一步：camera与控制队列（2026-12-16）

- 用户确认先实现能力查询及控制层传递，暂不修改网页参数表单。新增recording_capability_query（编码格式、帧率）及recording_capabilities（查询条件、实际Sensor模式、候选规格/推荐码率）；推荐码率单位bit/s。查询不接受草稿尺寸，不把一次选中的尺寸误当作整个列表。
- camera::queryRecordingCapabilities仅在控制线程访问已经准备且健康的录像链路；无录像预热、清理未完成、运行失败或重配待恢复时返回INVALID_STATE，不调用factory创建节点、不初始化/绑定、不切换Sensor、不释放/重配VENC。查询读取Sensor模式、实际录像SCL输入/输出能力、既有VENC候选，复用filter_recording_profiles筛选比例、尺寸、对齐和帧率，失败保持调用方原输出。
- 核对实际SCL输入与Sensor OutSize比例，ROI与输出比例不符返回UNSUPPORTED，不返回可能拉伸的候选。实际输入宽高及帧率同时限制列表，不允许候选超出输入放大。录像运行中使用已锁定的Sensor方向；未运行时若已有显示节点上报屏幕方向与源不同，返回WOULD_BLOCK，等待原有方向协调，查询自身不执行协调。无已有显示节点时以当前源方向为准，不为查询新建显示节点。
- 新增控制命令query_recording_capabilities，使用同一有界队列在控制线程执行；camera_result仅成功时携带capabilities，失败/取消/排队阶段无列表。请求编号/终态保留窗口仍按原规则，结果是查询当时的快照，后续准备必须重新验证。此命令暂不加入九个网页操作按钮及HTTP命令映射；本步不宣称HTTP已提供列表接口，下一步再接协议及参数表单。
- 新增查询条件及输出的业务类型；修改camera接口/实现、camera_control及controller执行/结果传递，operation_name补完整枚举转换，操作提示辅助函数可表达查询基础条件。扩展camera/controller测试，覆盖未准备不申请资源、成功候选和bit/s推荐、参数/编码失败不改输出、控制队列成功/失败载荷、录像锁定方向、停止后方向待协调及竖向筛选；CMake为生命周期测试补controller源码。
- 仅执行前端既有回归、静态审查及git diff --check；遵守用户规则未编译、未执行C++/HTTP测试或上板。平台getter内部行为沿用各adaptor契约，不把查询快照当作硬件资源预留或未来准备成功保证。


### 25.6 Web录像支持列表与下次准备参数（2026-12-16）

- 用户反馈此前已上板的网页控制/按钮手动测试未见问题；这一结果仅覆盖用户实际测试范围，不等同新能力查询或参数表单已验证。本轮继续接入录像列表查询和参数表单，保持当前生效配置与草稿分开，不自动停止/释放/重配已准备录像。
- 网页新增编码格式H264/H265/MJPEG、自动最大/列表指定尺寸、建议/手动bit/s码率；本轮帧率固定30/1、GOP沿用默认30，未增加帧率/GOP设置。编码菜单表示可查询的协议枚举，平台支持与否以查询和prepare结果为准，不能认为所有平台都支持三种编码。
- query_recording_capabilities纳入操作提示和HTTP命令，沿用请求队列及结果编号；成功结果携带查询编码/帧率、实际Sensor模式及profiles（宽高、建议bit/s码率）。列表查询仍只使用已准备的健康录像链路，因此初次可用默认自动参数prepare后查询。没有先查询时也允许按自动最大准备；不为显示列表申请硬件。
- 释放后保留浏览器内列表及草稿用于下次prepare；服务会话、Sensor宽高或所选编码变化后清空列表并回到自动尺寸，不跨服务持久化。实际prepare会重新读方向和列表校验，旧列表不是资源预留；显式尺寸与自适应方向冲突仍报错，不交换宽高。准备/运行/释放各按钮可用性继续由app业务规则控制。
- POST /api/commands新增严格表单解析recording_form.h；prepare_recording可带codec/fps_num/fps_den/size_mode/bitrate_mode，显式模式才接受width/height/bitrate_bps。能力查询只接受codec及帧率。缺失、未知、重复、不匹配字段和整数溢出/零值直接400，不进入控制队列；仅operation的旧默认请求保持兼容。其他操作拒绝录像参数，避免start承担配置选择职责。
- 网页提交前验证手动bit/s为1～4294967295整数，仅prepare携带草稿；启动/停止/释放不传草稿。参数编辑期间不会修改camera，也不会被状态轮询覆盖。操作提交和等待结果时暂停编辑，列表按受控值构造option文本，不插入任意HTML。
- 修改app/control/camera_control.h、app/web/web_server.cpp及web_page.h，新增app/web/recording_form.h和tests/recording_form_test.cpp；扩展前端和HTTP测试、CMake登记。Node行为测试覆盖自动参数、显式尺寸、bit/s不重复换算、超限拒绝及Sensor变化清空列表，既有按钮/进度测试继续通过；HTTP/C++测试覆盖参数传递、能力载荷及溢出，尚未编译执行。
- 仅执行前端Node行为/语法、静态检查和git diff --check，未编译、未执行C++/HTTP测试或上板。本轮页面、查询协议和参数应用需用户Docker编译后验证。


### 25.7 重新准备预览优先于未运行的录像预热（2026-12-16）

- 用户确认：预览未准备、录像已准备但未运行时，准备预览优先按显示方向对应的 size ratio 选择 Sensor setting。没有 Sensor 时直接创建目标源；已有健康录像预热源时复用原有 pipeline 重配机制，保留 Sensor/ISP/录像节点及功能申请，重配 Sensor、录像 SCL 输出和 VENC 预热配置，不启动录像，不重建 ISP 通道或重新加载 IQ。
- 仅在本次准备预览要求改变源比例、且旧显式录像尺寸与新比例冲突时，废弃旧尺寸选择意图，改为按新源比例选择支持列表中的默认最高录像分辨率；编码格式和建议/手动码率策略保留。本条是第25.6节显式尺寸冲突规则的特定例外，普通方向轮询仍拒绝冲突的显式录像尺寸，不交换宽高。录像正在运行时，冲突源切换返回 WOULD_BLOCK，不打断录制。
- 方向查询不支持时，有源沿用当前模式，无源沿用原初始横向模式。支持方向时，冷启动预览也直接按显示方向选择源及显示尺寸，无需先准备横向源再等待首次轮询。建议尺寸生成后再次核对方向，变化则返回 WOULD_BLOCK 并撤回本次准备。
- 预览准备前保存旧 Sensor 模式、录像请求、实际编码配置和录像 SCL 输出。新预览失败时先撤回本次预览申请，再精确恢复旧录像预热；清理或恢复失败保留恢复记录，禁止新准备/启动及绕过依赖直接释放录像，允许“恢复重配”或“释放预览”重试，即使预览尚未准备成功。Web 状态、提示与操作可用性公开该待恢复状态。
- 修改 camera、业务状态/操作提示及 Web 状态文案；新增生命周期及可用性用例覆盖同方向复用、冲突尺寸改自动最高、手动码率保留、录制中拒绝切源、方向变化撤回、编码重配失败、新预览失败及清理失败后的显式重试。按用户规则未编译、未执行 C++ 测试或上板，前端 Node 回归和静态检查不能代替硬件验证。


### 25.8 独立测试中心与第一阶段实现约定（2026-12-16）

- 用户确认新增“测试中心”标签页，测试在板端执行；关闭网页或断网不取消，重新连接可查询和停止。未来新增 camera 业务接口时同步考虑协议无关控制命令、参数/状态/可用性及 Web 调用入口，不将 HTTP、页面或测试调度下沉到 camera/HAL。
- 测试模块独立于 Web，位于 app/testing；通过现有主线程控制队列执行，Web只持测试提交/停止/快照接口。第一阶段提供预览循环、录像循环、交叉生命周期用例，按次数、间隔配置，失败即停；Monkey、底层模块专项和图像/文件完整性检测后续接入，不能把控制流程成功当作画质或录像完整性通过。
- 同时一个测试任务。开始时由控制入口原子取得独占使用权：有排队/执行命令、方向轮询、状态查询异常、实际录像运行/残留运行申请或待恢复清理时拒绝，不抢占录制。测试期间服务端拒绝普通控制提交并暂停自动方向轮询，仍允许快照及测试停止；不能只禁用网页按钮。
- 已确认资源策略：测试前停止预览并释放现有预览/录像预热，结束、停止或失败时清理测试资源，保持全部释放，不恢复原预览/录像预热。停止是等待当前调用返回后不再推进用例；超时记录失败但不强杀硬件调用。清理失败单独公开，释放控制权后允许常规恢复。
- 录像测试使用有限持续时间和显式测试码率，开录前检查剩余空间，关闭后只删除本任务实际创建的录像文件；删除/清理失败则停止后续轮次。测试过程与汇总进入现有有界日志，内存保留有界步骤记录，不无界保存报告。
- 当前实现：app/testing/test_control.h/.cpp 定义协议无关任务接口及快照；test_runner.h/.cpp负责主线程推进；test_recording_files.h/.cpp负责受限文件管理。controller新增camera_control_session的独占使用权，主循环每次tests.tick后执行一条控制命令，退出先停止Web、排空测试清理、再close controller及camera.stop/deinit。测试对象销毁前必须先停止外部提交并完成上述排空，不由析构另开硬件控制线程。
- 首批参数：preview_cycle、recording_cycle、combined_cycle；轮数1～10000，步骤间隔100～60000ms，启动后保持1000～5000ms，步骤超时30秒。一次只提交一个步骤；测试内使用显式2000000bit/s，开录前至少32MiB空闲，主循环观察到测试文件超过8MiB时停止并清理。保持时间、文件大小和超时均受主线程调度及同步硬件调用影响，不保证硬实时上限。最近64步和最近一个任务汇总在内存，进程重启不续跑，详细步骤写入已有轮换日志。
- 文件归属：camera_status提供最近候选recording_path、递增recording_sequence及独立的recording_file_created。hal_bitstream_sink新增可选get_created_path；308G原子排他创建成功后才记录实际路径，stop后保留，下一次set_path成功清除。设置候选路径不等于文件已创建，开录失败时禁止删除其他写入者创建的同名文件；不支持实际创建查询的后端不能据候选路径删除文件。删除失败须日志提示具体路径；释放控制权后禁止自动重删旧路径，新测试仅在该遗留路径已不存在时继续。
- 清理阶段的首次错误必须保留；后续重试仅确认资源释放，不能覆盖写入/同步/关闭错误。清理错误独立汇总，即使最终没有残留也报告failed及非零cleanup_status。task状态passed仅表示所执行接口和管理状态符合预期，不验证图像出帧、画质、实际编码帧或录像内容完整性。
- Web新增/api/tests/status、/api/tests/start、/api/tests/stop及同源/testing.js。任务提交/停止沿用服务会话头，严格校验表单、范围和任务编号；202仅表示接收，忙/旧任务编号409，参数错误400，未接测试接口503。页面只查询快照及提交意图，不执行测试步骤；重连读取当前任务，超时/断网不自动重发，普通控制被服务端使用权保护，任务停止入口不受普通相机忙状态限制。
- CMake新增独立sv_hal_testing静态目标；Web最初只借用可选test_control指针（现按第27节经App入口提交测试命令），关闭Web仍可由其他协议接入执行器，SDK Make沿用app递归源码收集。新增tests/test_runner_test.cpp、tests/test_page_test.js，扩展controller/availability/camera生命周期/HTTP/raw文件用例；覆盖控制竞争、录制中拒绝、停止等待、超时、状态不符、空间/文件限制、创建归属、首次清理错误及断线/服务会话变化。
- 本轮原相机页与测试中心Node行为测试、页面JS语法、HTML/构建源文件静态核对及git diff --check通过；已做独立代码审查并修正归属与清理汇总问题。按全局规则未编译、未执行C++/HTTP测试、未上板，不将前端测试及静态审查写成板端功能已通过。


### 25.9 Monkey 随机操作与动作目录扩展（2026-12-16）

- 用户反馈第25.8节测试中心在其上板测试范围内成功；本节新增Monkey尚未编译/上板，该反馈不覆盖新逻辑。用户确认首版Monkey从当前状态允许尝试的预览/录像四阶段动作中选择，不混入专门的非法调用或预期失败用例；任意非预期错误、状态不符、超时及清理错误都停止并清理。
- 用户补充要求新增功能易接入。新增app/testing/test_actions.h/.cpp：test_action统一登记operation、受控name、eligible快照谓词、command命令工厂、verify前后状态校验。默认camera_test_actions目录登记8个生命周期动作；test_runner只查目录、调用契约，不为每个新随机动作增加业务switch，也不在Web维护可用动作表。目录支持构造时注入，引用及回调寿命须覆盖执行器，任务运行期间不得修改；名称限1～64个小写字母、数字和下划线，操作不得重复，清理动作不可缺失。
- 新接口接入顺序：先完成camera及协议无关控制命令/状态，再在动作目录加入适用条件、参数工厂及后置校验，并增加状态/失败用例；默认随机目录的候选顺序、选择规则或命令语义变化时更新算法版本。Web只在新增业务需要新的参数/结果时扩展表单或展示，不定义或执行随机动作。新增资源类型还须显式扩展对应任务的清理和资源上限，不能仅注册动作就假定已具备安全清理；当前强制停止与文件策略只覆盖录像。
- Monkey参数独立于轮数：operations为1～10000个成功完成的业务动作（包含正文中到时优先停止）；seed为uint32全范围0～4294967295，默认1；interval_ms沿用100～60000ms，active_ms为录像最长保持1000～5000ms。初始及最终清理不计操作数，失败步骤仍记录，completed_rounds不用于Monkey进度。原三种循环表单及行为保持，Monkey表单仅接受case/operations/seed/interval_ms/active_ms，拒绝多余rounds、重复项、溢出及缺项。
- 选择算法v1使用固定LCG32（state=state*1664525+1013904223，按uint32取模），以高位乘法映射到按目录顺序筛出的候选；不使用各标准库实现可能不同的随机分布。候选复用业务层camera_operation_reason，忽略独占会话导致普通网页按钮禁用的全局提示；状态查询异常、清理/恢复未完成等不继续选择。可用性仅表示允许尝试，平台仍可能拒绝动态绑定/模式切换，返回错误则按失败处理，不伪造成功或自动跳过。
- 任务快照/日志增加seed、algorithm_version、completed_operations；最近步骤增加action_number、random_state、forced、before_state/after_state。状态摘要用受控数字/标记记录两功能生命周期、清理/恢复、Sensor/预览/编码配置与文件创建序号，不暴露任意文件路径。Monkey每步提交后执行前打印begin，完成后打印状态及结果，便于卡住时定位；原循环保持简短步骤日志。最近64步和轮换日志均有界，不能保证长测历史永不覆盖；相同种子/算法/候选状态才能得到相同序列，不承诺硬件时序或外部屏幕方向复现。
- 开录按提交时刻设置active_ms截止时间，等待间隔不得跨过该截止时间；到时优先停止录像并标记forced，该动作不消耗随机数。仍等待已提交调用返回，不强杀同步硬件操作，所以不是硬实时录像时限。任务预算耗尽、用户停止或失败统一进入原清理流程；沿用32MiB空闲、8MiB观察上限、只删除已确认由本任务创建的文件、禁止跨任务重删路径及首次清理错误保留规则。
- 后置校验除本功能目标状态外，还检查另一功能生命周期及普通启停/释放时的既有配置；准备预览/录像允许此前确认的源协调，录像运行时仍要求源/编码配置保持。自动重配等异常用统一healthy_test_state在选择前及每个动作后检查，最后一个动作也不能把错误留给清理掩盖。
- 新增动作目录并接入sv_hal_testing构建，修改test_control/test_runner、测试中心表单/页面及规则；扩展C++用例覆盖种子确定性、可用候选、注入新动作无需改调度器、到时停止、跨功能配置、最后动作异常、停止清理及参数边界。Node用例覆盖Monkey参数分离、uint32种子、动作进度、前后状态/forced显示及溢出拒绝；C++/HTTP测试代码尚未编译执行。按用户规则仅运行两组页面Node行为测试、实际JS语法、HTML/依赖/构建静态核对及git diff --check；已做独立审查，真实Monkey效果及平台动态操作仍需用户Docker编译/上板验证。


### 25.10 BSP 屏幕方向模拟与旋转测试（2026-12-16）

- 用户确认采用BSP辅助函数：set_screen_orientation_test(bool)切换来源，set_test_screen_orientation(screen_orientation)设置模拟值。关闭时query_screen_orientation按原path读取；开启时不访问path，尚未设置方向立即failed且保留输出，不阻塞。重复开启保持值，关闭清空，重新开启须再次设置；非法方向或未开启时设置失败。互斥锁保护开关与值，真实节点I/O不持锁，与切换竞争的在途查询按进入时所选来源完成。
- HAL新增可选orientation_test_control能力，factory默认返回nullptr，308G工厂实现并借出接口。app/main将该接口注入controller；通用camera/Web不引用308G BSP，正常hal_display查询契约不改变。BSP模拟属于当前进程全局，同一进程同一时刻只有测试会话使用，不能多个相机独立模拟不同屏幕；factory寿命覆盖controller，析构尽力关闭模拟。
- test_portrait/test_landscape/test_orientation_release为测试专用队列操作，普通submit拒绝，HTTP普通命令映射不接这三个操作；仅独占会话提交，由主线程依次开启、设值、调用现有camera.pollDisplayRotation。无预览时只设置方向供后续prepare读取；录像运行/残留运行申请时在开启/改值前返回WOULD_BLOCK，不打断录像。此轮随机测试不将该预期忙结果视为成功，不在运行录像时抽取旋转动作。
- controller向状态快照合并orientation_test_supported及test_rotation，Web展示可用性但不操作平台。正常退出、停止及失败清理在释放录像/预览后追加test_orientation_release，最后资源校验要求模拟已清除；关闭命令也检查两功能资源/运行申请及恢复记录，清理失败不能提前切回真实方向。任务报告失败并归还控制权，但有残留模拟时普通准备/启动被拒绝，停止/释放/恢复仍可执行；主线程轮询在确认残留资源全部释放后关闭模拟并发布状态，新测试初始清理也可重试归还。析构及308G工厂析构再尽力关闭。关闭模拟只恢复下一次读取来源，不直接强改仍保留的图像链路；正常链路变化仍经原方向检查。
- 新增rotation_cycle：先模拟竖向，再准备/启动预览、准备自动录像预热，模拟横向并检查，再模拟竖向，停止/释放后归还方向来源。后置校验预览运行申请保留、Sensor/预览尺寸及录像预热方向与目标一致，固定显式测试码率下编码格式、帧率、码率控制、bit/s码率及GOP不得因旋转改变。平台不支持时启动前拒绝该用例，网页提示；平台支持时Monkey动作目录追加横竖向动作，方向已相同或录像运行时不选，退出归还。候选目录改变，算法版本由1升级2，同种子跨版本不承诺相同序列。
- 模拟绕过物理开关与驱动，不验证GPIO事件、机械动作或真实驱动异常；仍执行真实Sensor/SCL/VENC预热调整、保留ISP的原重配路径。两次方向查询之间不变由测试会话串行调度保证，不要求多查询API原子一致。
- 增加BSP开关/未设置/非法值/关闭恢复/并发查询、controller正常客户端拒绝/录制保护/实际camera模式与预热变化，以及执行器正常/停止后关闭模拟等C++用例；前端补不支持平台禁用及用例选择。按用户规则未编译、未执行C++或HTTP测试、未上板。前端Node行为、页面语法/结构及静态差异检查不等同硬件验证。


### 25.11 Monkey录像锁定方向下的预览候选筛选（2026-12-16）

- 日志任务2、种子58、算法2：动作140在无预览时模拟竖屏，只改方向来源，Sensor仍3840x2160；动作141启动横向录像；动作142准备预览要求竖向源，camera按原保护返回WOULD_BLOCK(-5)，任务完成141步后失败，清理成功。属于已知业务冲突未被Monkey候选过滤，不修改camera录制保护、不统一忽略忙错误。
- 测试动作eligible仅在prepare_preview、已有模拟方向且录像运行/残留运行申请时核对实际Sensor比例：0/180对应9:16，90/270对应16:9。比例冲突、查询失败或尺寸不可用时排除；同方向仍允许，录像停止后仍允许预览优先切源，无模拟方向沿用原规则。当前比例遵循已有自适应Sensor选择规则，不把其他硬件错误伪装成成功。
- 修改app/testing/test_actions.cpp/.h、tests/test_runner_test.cpp及本规则。候选规则变化升级算法版本3；旧种子跨版本不保证相同动作序列。新增冲突/同向、两方向、查询失败、残留运行及停止后可选用例；按规则未编译、未执行C++或上板，运行前端回归及静态差异检查。

## 26. 独立云台能力与首版智云接入（2026-12-17）

### 26.1 已确认的设计约束

- 云台是独立设备能力，与camera并列；`hal::gimbal_hal`不继承视频节点、不加入pipeline。`node_factory::create_gimbal()`为可选创建入口，无实现的平台返回空。通用app/HAL不包含智云或308G类型，Web不访问串口和BSP。
- 首版支持通信初始化/释放、能力及状态查询、电机使能、三轴速度、停止手动移动和回中。物理供电与协议电机使能分离；初始化不自动开启电机，释放不自动折叠或物理断电。设备供电须在外部准备就绪；不移植PocketManager的折叠、追踪、轨迹、全景等业务。
- 速度为归一化[-1,1]，不宣称度/秒。App将摇杆三轴输入乘以速度比例；智云适配层沿用绝对值小于0.1时发送零速的行为，通过能力信息告知最小有效输入；不自动放大小输入。正负沿参考协议轴方向，上板核对实际安装方向。
- 按住持续续期，松手立即请求停止；默认100ms更新、500ms未续期即使输入失效并请求停止，参数集中于`gimbal_timing`。500ms不等于机械停止上限：停止不能强行打断在途串口事务，网络和线程调度也不是硬实时。
- 控制凭据及递增序号防止旧输入续期；松手只撤销对应凭据，全局停止可撤销当前控制者。停止优先于待执行的离散命令，撤销旧移动输入，后续新控制凭据不接受旧输入。网页失焦、隐藏和离开页面尽力归还，板端超时不依赖页面继续运行。
- 云台通信由独立工作线程串行执行，HTTP/主线程只提交命令或读取快照，不等待云台串口。最新速度覆盖旧输入，不堆积速度指令；离散请求只保留一个待执行项，忙时明确拒绝。已接收与执行完成分开显示；只保留最近完成/取消标识，不承诺长期请求历史。
- 三轴发送不是原子事务；部分失败后尽力三轴零速。协议应答不等于机械静止，回中应答不等于回中完成，零速也不保证取消云台内部其他自动动作。通信故障必须报告停止未确认，不能伪造已经停止。

### 26.2 当前实现及验证边界

- `app/gimbal/gimbal_control.h`最初作为前端控制边界；用户随后确认按第27节将其收为App内部接口，前端统一提交App命令；`gimbal_controller.*`维护控制权、输入有效期、线程与结果。Web新增独立`/gimbal`页面及`/api/gimbal/status`、`/api/gimbal/control`，沿用HTTP会话和大小限制，只依赖通用控制接口；关闭Web构建不影响云台模块。现有camera Monkey不自动加入真实机械运动。
- `hal_adaptor/zhiyun/zhiyun_gimbal.*`实现HAL并保护内部并发；`bsp/308g/gimbal/zhiyun_protocol.*`、`zhiyun_serial.*`独立维护协议与Linux串口。参考来源为`sv_stream_demo/gimbal/gimbal_controller.{h,cpp}`及PocketManager的初始化/速度调用，未包含或链接参考应用源码，未修改公共sv_element。
- 308G工厂默认`/dev/ttyS2`、921600波特率，可用`SV_HAL_GIMBAL_DEVICE`覆盖路径。串口使用协作式独占锁，同进程的不同本地实例也不能重复占用；不保证阻止不遵守锁约定的其他程序。不要同时启动原camera进程控制同一串口。
- 一次收发共享steady_clock截止时间，默认100ms；检查14字节帧头、长度、命令及CRC，不照搬参考实现逐字节重新计时。无可靠事务序号，超时/异常后锁住后续事务，只尽力发送三轴零速但不信任回包。恢复须显式释放、检查设备并重新初始化；初始化成功后由app先清零旧手动速度，不自动恢复摇杆输入。缓存状态不等于实时测量，可显式刷新电机/错误状态。
- CMake与SDK mk纳入源码；C++测试覆盖协议CRC/速度、伪终端通信/总超时锁定、真实适配层初始化及三轴部分失败后的紧急清零、控制权/有效期/在途停止/关闭竞争、HTTP参数边界，页面Node测试覆盖申请未完成即松手、动态调速及停止未确认禁用。按用户规则未编译、未执行C++/HTTP测试、未上板；Node通过及静态检查不代表硬件协议、安装方向或机械停止效果已验证。


## 27. 统一App命令入口（2026-12-17）

- 用户确认：Web应发送协议通知App，由App业务函数控制gimbal对象，不能向Web注入gimbal专用控制接口。该规则替代此前第24～26节前端分别借用camera_control/test_control/gimbal_control的入口设计；页面合并单独处理，本轮不修改页面布局。
- `application_control.h`定义协议无关的App命令、接收结果及状态/结果查询接口；相机、测试和云台命令通过类型明确的submit入口提交。Web只持有`application_control&`，不持有或取得camera、test_runner、gimbal控制接口和HAL对象；不包含具体controller或平台实现。HTTP仍负责URL/表单解析、会话/参数校验及响应编码，不解释硬件协议。
- `application_controller.*`是App组合与业务入口：借用现有相机/测试调度器，私有持有云台控制器，提供初始化、释放、电机使能、回中、停止、刷新、申请控制权、摇杆更新及归还控制权等具名业务函数。云台命令参数由App转换为内部调用；`gimbal_types.h`单独保存共享数据类型，不向Web暴露云台控制对象。
- App生命周期锁只保护接收开关和在途请求计数，不跨相机/测试/云台业务调用持锁；慢SD卡上的测试文件操作不能阻塞云台提交。关闭时先拒绝新请求并停云台，再等待此前接收的提交结束；借用对象仍由调用者保证寿命。App提交只进行短时状态保护、排队或输入更新，不在HTTP线程或相机主线程等待串口；相机硬件执行仍由主线程process_one，测试由主线程tick，云台通信仍由独立线程负责。App不新建一个阻塞全部功能的硬件调度队列，也不改变100ms输入更新、500ms有效期、旧凭据失效或停止优先处理规则。
- 各模块编号保持原有作用域；App返回接收结果不代表异步硬件完成。相机经query_camera_command_result查结果，云台经gimbal_status查最近完成标识，测试经testing_status查任务；不将不同模块请求号混用。HTTP地址、会话字段和正常页面命令载荷保持兼容；无云台的平台状态明确supported=false，操作返回不支持。
- main先构造camera/controller及test_runner，再构造application_controller，最后启动Web。退出先stop Web并等待回调退出，沿用原测试清理，再关闭App云台线程，最后close相机controller并清理camera；App不能替代原相机/测试资源清理。借用对象须覆盖App寿命。关闭Web构建后App命令及业务对象仍可供其他前端使用，移除Web无需修改云台业务。
- 新增application_controller_test，通过App接口配合真实云台控制器和HAL替身验证命令分发、结果查询、速度换算、松手/旧凭据拒绝、慢测试调用与云台停止隔离、异常展开/在途关闭等待、关闭拒绝及无设备能力；HTTP测试改为仅注入App接口替身。按用户规则未编译、未运行C++/HTTP或上板，静态检查和页面Node验证不等同硬件验证。

- App状态查询接口统一使用query_camera_status、query_gimbal_status、query_test_status命名，明确表示查询状态；避免在相机业务接口中用snapshot表达状态查询而与拍照混淆。本次仅调整接口和调用名称，不修改状态数据类型、HTTP路径或运行行为。

- 相机内部camera_control及camera_controller的状态查询统一使用query_status()，App入口query_camera_status()向下调用它；同步测试执行器、接口替身和生命周期用例。状态结构camera_control_snapshot及内部缓存变量保持不变，本轮不改云台模块的同名方法。

## 28. 可选SNH/1 USB HID前端（2026-12-17）

- 用户确认增加与独立电脑端sn_webhid匹配的设备端HID协议。电脑端代码仍独立于本仓库；设备端`app/hid`只借用application_control提交App命令及查询结果/状态，不包含camera/gimbal控制器、HAL实现或平台协议，不修改sv_stream_demo、sv_element和USB驱动。
- 参考HidService的“收发回调→协议分发→应答”职责划分，但旧HidService实际走ttyGS0/ACM；本实现使用`/dev/hidg0`的原生HID报告，不直接移植旧AA BB CC协议。核对本项目内核f_hid.c原样读写报告后，设备端按64字节处理：首字节Report ID=AA，后63字节为SNH/1数据；上位机WebHID的API独立传Report ID。实际板端端点组合、Windows与USB收发仍需上板确认。
- SNH/1：固定SN标识、版本1、请求/应答类型、命令、32位请求号/会话、分包序号/总数/长度、42字节载荷、CRC16/XMODEM；字段小端，JSON为UTF-8。单消息最大16KiB、最多391份报告、16条重组记录、2秒重组总期限；重复分包不延长期限，冲突/CRC/长度/填充错误不执行命令。
- app_endpoint经系统随机种子派生非0会话，每次成功hello都轮换。浏览器关闭HID句柄不一定产生USB断开，所以不能只在进程启动时设固定会话；新hello归还本HID旧凭据，清空旧重组/编号记录，允许主机请求号重新从1开始。此会话是隔离机制，不是认证或加密。
- 会话内请求号单调递增；最近64条缓存完整请求与应答，完全相同的重复请求只回已有结果，不重复执行业务或续期。编号冲突拒绝；缓存淘汰后仍按最高已接收编号拒绝旧请求，不因淘汰允许旧动作重新执行。先登记请求再进入业务，异常时也不重做可能已执行的动作。
- 首版映射hello、status、camera、cameraResult、gimbal，与上位机已实现目录一致。相机只接预览/默认参数录像四阶段，异步结果保留queued/executing/completed/cancelled语义；cameraResult仅查询本HID会话提交的相机编号。状态来自App缓存，查询失败返回错误，不伪造就绪。云台初始化/电机/回中等仍经App业务函数，摇杆只接受本HID申请所得凭据、正整数安全序号、有限归一化轴值与速度。
- HID重连、写失败和停止只归还本会话持有的摇杆凭据，不用全局停止误伤其他前端；主动stop命令沿用App全局停止语义。旧凭据归还不会停止新控制者。App本身的100ms更新/500ms有效期保持，断线或页面失效后的最终停速仍由板端App有效期保护，不能宣称机械已停止。
- cJSON 1.7.19本地原样保存于third_party/cjson（MIT），仅可选HID模块依赖；CMake/SDK均设CJSON_NESTING_LIMIT=16。上层只接受最多16字段平面请求对象，严格检查字符串/Unicode转义和JSON数字语法，拒绝重复键、嵌入/转义NUL、未转义控制字符、非法UTF-8、非有限数和多余字段；不支持任意平台透传，不向HAL传播JSON类型。
- hid_service持有独立收发线程，POSIX节点采用非阻塞打开和协作式独占锁，节点未出现时每秒等待重试。读取/写入poll切片50ms，整条应答写入期限1秒；短报告丢弃，报告短写作为连接故障，不按字节流跨报告拼接。停止通知重试等待并join；所有协议前端先停，再由原主线程完成测试清理并关闭App/相机。服务存活不等于USB已连接或握手成功。
- 构建开关SV_HAL_ENABLE_HID独立于SV_HAL_ENABLE_WEB，关闭时排除HID源码及cJSON；hal_build.sh纳入SV_HAL_ENABLE_HID=1并保留注释。运行时SV_HAL_HID_ENABLE=0可禁用，SV_HAL_HID_DEVICE可改/dev下节点。程序只等待节点，不自行运行gadget脚本、不切换USB模式、不启动UVC送帧，也不修改网络。UVC+HID模式4需用户另行配置，RNDIS切断意味着Web/Telnet会断开。
- 新增协议、App边界和服务线程C++用例，覆盖固定主机向量、CRC/分包边界、重放/淘汰、字段/会话/控制权、异步结果、节点晚出现和写阻塞时退出。按规则未编译、未执行C++/HTTP、未上板；仅进行了上位机TS编码与独立Python/固定C++测试向量的字节核对、页面Node回归、构建/依赖/脚本静态检查，不能把这些描述为C++协议实现或USB硬件已验证。


## 29. UVC设备端：已确认目标（2026-12-17）

- 用户确认先支持 sv_hal 板端 UVC，MJPEG 与 H.264 两种格式均纳入目标，由主机协商选择当前格式；上位机后续使用独立 guvcview 项目。本轮不增加 Web 支持、不启用 RNDIS；不删除现有 Web/HID 代码，HID 排查暂停。
- 支持 UVC 与本地预览共存；308G 上 UVC 与本地录像互斥。主机请求拉流时，允许释放已准备但尚未开始的录像预热资源；若录像已经运行，则拒绝 UVC 拉流，不自动中断录像。App 串行协调业务，adaptor/BSP 校验实际资源冲突。
- UVC 业务控制仍通过 App 公共入口执行，视频数据独立传输，不把 USB 报文、实体编号和 SDK 类型写入 camera 的通用接口。参考 PocketManager，但不包含或链接 sv_stream_demo 源码。
- 用户补充确认四阶段恢复：UVC 准备失败时尝试恢复接管前的录像预热；`stopUvc()` 仅停流、保留 UVC 资源并继续与录像互斥；`releaseUvc()` 成功后恢复预览所需配置，不自动重新准备录像。用户须再次调用 `prepareRecording()`；UVC 释放失败或存在清理/恢复遗留时拒绝录像准备，重复调用防护不能代替实际资源检查。
- 当前仍处于具体设计阶段，未实现 UVC。规格表、资源回退与恢复、线程退出以及标准控制/XU 接入方式见设计提案 `/home/sunxilong/work/tftp/my_doc/my_documents/sx_works/2026-12-17-sv_hal-UVC设备端设计.md`，其中待审阅细节不能当作已经确认或已经实现的规则。


### 29.1 UVC视频首版代码接入（2026-12-17，未编译/未上板）

- 新增`hal/hal_uvc.h`的协议无关规格、设备服务/事件接口和UVC码流消费者，新增`HW_TYPE_UVC_SINK`及身份名称。factory按默认逻辑身份创建服务；同一工厂的服务与sink共享平台上下文，不用App全局裸指针。其他平台明确不支持。
- camera增加prepareUvc/startUvc/stopUvc/releaseUvc及关键帧请求；通过独立`uvc`功能申请Sensor/ISP、SCL实例1、VENC及UVC sink，与预览共享公共源。录像运行拒绝；未运行预热可接管；准备失败保留快照恢复原模式、预览和录像配置；正常release不重建旧预热。失败清理记录阻止录像准备，重复release可重试。
- UVC有资源期间冻结自动预览重配，保持主机协商尺寸；release后按最新方向恢复，缺少方向/尺寸建议能力时恢复接管前预览基线。相机测试会话不能获取已由UVC持有的资源。本阶段没有增加网页按钮或HID命令。
- `app/uvc`只借用application_control和HAL设备接口；回调登记目标，主线程tick提交并查询相机命令结果。超时/关闭产生新的目标代次，旧请求完成后补偿release；满队列保留停止待办。settled只表示事务结束，不代表硬件清理成功；join汇总清理失败，camera仍保留可重试记录。
- 308G新增`bsp/308g/uvc`与`hal_adaptor/sigma/uvc`。有界队列限制4帧/12MiB，平台缓冲共享持有，MMAP复制检查实际容量；MJPEG丢弃旧完整帧，H264溢出后等待同一访问单元含SPS/PPS的IDR，主线程请求关键帧，不能宣称请求已产生IDR。
- 核对发现公共SS_UVC忽略启动回调失败、DISCONNECT不触发App停流、部分缓冲/线程失败未处理，因此本项目独立维护`bsp/308g/uvc/sdk`局部副本，`SOURCE.json`记录原始路径/校验值。修正App完成后才启USB、断连收尾、实际缓冲数、格式验证和线程创建状态；不修改公共SDK、不链接公共ss_uvc。当前拒绝标准业务控制、XU和STILL拍照，未接入的SDK示例控制/固件更新不当作可用业务。
- SDK及独立部署脚本当前列出MJPEG/H264各5档：720x1280、1080x1920、1280x720、1920x1080、3840x2160，30fps；描述符与本地表已静态核对，但USB带宽、4K/MJPEG稳定性尚未确认，不承诺所有声明档位已可用。
- 新增SV_HAL_ENABLE_UVC；SDK make及CMake关闭时排除UVC服务/平台源码。本轮hal_build.sh选择UVC=1、WEB=0、HID=0，main只开本地预览、不预热录像。`resources/sv_hal_uvc_configfs.sh`为独立SDK脚本副本，手动无参配置纯UVC，会断开旧USB网络；main不执行脚本。默认自动识别UVC输出节点，可用SV_HAL_UVC_DEVICE指定路径。
- 已补充camera_lifecycle、node_identity及uvc_frame_queue/uvc_service测试源码，覆盖接管/回退、互斥、预览恢复重试、队列溢出和退出时在途请求。仅进行静态差异、脚本语法、表一致性及源码审查；未编译、未运行C/C++测试、未上板，仍须Docker编译及实际MJPEG/H264验收。


### 29.2 UVC prepared含义修正（2026-12-18，替代第29/29.1节对应旧生命周期）

- 用户确认：prepared表示此阶段能预先申请的资源已准备；对UVC不表示视频尺寸已选定。308G prepare对应初始化UVC框架、注册平台回调等工作，不申请或锁定Sensor/VENC规格。SDK细节仅由adaptor/BSP执行，不能要求camera预先确定UVC尺寸。
- `app/uvc/uvc_service::prepareUvc(path)`不接收视频规格，只请求HAL设备prepare。返回OK表示请求接收，`preparation_status()`区分WOULD_BLOCK（等待节点/初始化中）、OK（框架实际就绪）及失败；main不能把创建后台线程成功当作prepared。服务已prepared时，未拉流不会阻止预览旋转或本地录像预热。
- 主机选定规格后，通过App提交`camera_operation::start_uvc`，按值携带uvc_stream_config；camera::startUvc(config)内部申请与启动本次视频链路。原公开prepareUvc(config)收为私有prepareUvcStream，原视频资源标志改名uvc_stream_resources_ready；不将它作为USB服务prepared状态。
- 主机停流经App调用camera::stopUvc，停止并撤回本次视频资源，恢复预览所需Sensor方向；不关闭平台框架、注销回调或清除服务prepared。再次拉流可选择另一组规格。该规则取代此前“stop保留固定规格视频资源、release后才恢复Sensor”的描述。
- 服务释放由main先beginReleaseUvc，持续tick/执行相机命令至settled，再releaseUvc等待HAL设备退出。清理失败返回错误，不宣称已释放；成功后同一服务对象可再次prepare，重复prepare/release不重复注册或释放。主机停流与释放USB服务是不同操作。
- 视频链路启动失败的事务回退快照保留到start成功；内部资源申请成功但实际启动失败，同样尝试恢复原录像预热，不能过早丢弃旧配置。恢复失败保留可重试记录。
- 本轮修改生命周期及命名，不声称已经实现录像/UVC运行期间预览独立旋转适配；该能力仍需单独实现。录像prepared跨Sensor切换及stop后方向协调沿用现有实现，后续按用户六点要求继续核对。
- 同步main、HAL、308G adaptor/BSP、App控制器/可用性及camera_lifecycle/uvc_service测试源码。助手未本机编译或运行C++测试；仅静态检查。本轮之前用户已在板端确认UVC可发现、横向4K在竖屏下预览等比例留黑边，不能当作本轮生命周期修改已上板通过。


### 29.3 编码运行期间预览方向适配（2026-12-18，未编译/未上板）

- 用户反馈UVC拉流期间从竖屏拨到横屏，屏幕仍按旧竖向布局显示。源码原因：pollDisplayRotation在UVC持有资源时直接退出；linux_fb仅按输入宽高是否超面板推测旋转，未接收实际屏幕方向。该行为与用户要求不符，本节替代29.1中“UVC资源存在时冻结全部预览适配”的限制。
- HAL显示接口新增set_presentation_rotation：只控制显示端等比例内接、居中黑边和方向补偿，不改变上游media info、SCL尺寸、Sensor或编码规格。默认不支持；308G adaptor转给本地linux_fb，原子保存方向，显示线程每帧读取一次。实际屏幕方向仍由App查询，BSP不新增一套屏幕状态轮询。
- camera在UVC/录像运行时继续读取方向并调用显示呈现接口，随后返回，不进入原pipeline重配置路径。正常无活跃编码时沿用已有Sensor选择/预览缩放流程；存在UVC回退或预览恢复遗留时不越过恢复屏障。显示呈现失败反馈错误，保留原显示配置，后续可重试，不停止编码。
- BSP新增preview_layout.h/.cpp计算逻辑屏幕内接尺寸和逆向旋转采样。0/90/180/270均有像素映射；本板实际方向仍只报告0/90。每帧清黑目标显存页后按既有stride写入，保持双页显示规则，不镜像、不裁切主体。接口未调用时保持旧显示策略。
- 本版复用固定的SCL预览输入，不暂停pull或重绑链路。显示线程对现有低分辨率预览进行最近邻软件缩放；从小预览放大可能降低清晰度，增加的CPU负载须上板评估。后续若优化硬件预览分辨率，必须另行保证编码公共源与运行申请不受影响。
- 新增preview_layout_test，覆盖竖屏横向源大黑边、横屏显示面积、竖向源侧边布局、四方向角点/全像素边界及非法输入；camera_lifecycle增加UVC/录像运行期间方向变化、显示失败重试、固定Sensor/编码对象及零上游启停/重配事件断言。旧“录像运行时旋转必返回WOULD_BLOCK”的用例改为验证只更新显示。
- 修改camera.cpp、HAL显示接口、308G显示adaptor和linux_fb、CMake及测试源码；SDK make自动收集本地BSP新helper。仅静态差异、接口引用和独立几何算式核对，未编译、未运行C++测试、未上板。不能把软件代码完成当作板端无丢帧/无CPU影响已验证。


### 29.4 UVC基础曝光与云台控制（2026-12-18，设备端未编译/未上板）

- 用户确认基础ISP通路先接自动/手动曝光和曝光时间；标准CT控制承载曝光，Customer XU承载云台。电脑端为独立guvcview项目，不接Web/RNDIS，不引入两个项目间的源码/构建依赖。
- 协议适配只借用application_control提交命令及查询结果。camera主线程访问HAL ISP；SDK事件线程不得直接操作camera、gimbal_controller或平台ISP。云台仍由App独立执行线程处理串口。
- HAL曝光时间为微秒，UVC Exposure Time Absolute为100微秒单位；308G只在ISP运行且IQ就绪后接受控制。手动曝光前必须切手动模式，当前模式及曝光从SDK实际读取；范围为100微秒至当前帧周期内按100微秒向下对齐的最大值。首版UVC默认手动时间策略为10毫秒（受最大值限制），自动模式映射Aperture Priority=8，Manual=1。
- 部署脚本在USB绑定前通过可写bmControls声明CT AE mode/exposure absolute，清除未实现的PU控制；缺少节点或写失败中止配置。不能沿用旧脚本描述符而声称PC标准控件必然出现，无需修改内核。
- 本地SDK有界回调仅在SET DATA完整到达后执行业务；长度、接口、方向、selector校验失败则拒绝。每次新SETUP清除旧待处理状态，DATA只消费一次，标准曝光同步等待App完成（800毫秒），超时不重发、不当作未执行。
- SVC1固定64字节，小端、版本标识、随机非零会话、单调32位请求号；最近一次相同请求只回缓存，不重复执行或续期；其他旧号拒绝。hello更换会话并归还旧云台凭据。断线/服务关闭只归还本协议拥有的凭据，不用全局停止误伤其他前端；显式STOP保留App全局停止语义。此会话不提供认证。
- guvcview独立GTK页和后台USB线程，按所选视频节点的bus/device及GUID寻找XU，再校验长度/能力/版本；不直接固定使用unit2控制任意摄像头。方向按住期间每100毫秒发送新的输入，松开、失焦、页隐藏、切换设备和退出归还凭据；GTK心跳250毫秒失效停止续期，App500毫秒输入超时机制保留。
- 云台接收状态与异步完成状态分开显示，每500毫秒读取App缓存；缓存不是连续机械测量，停止应答不保证机械已静止。首次需要依次连接、初始化、电机使能后才可取得方向控制权。
- 新增设备端uvc_controls_test源码；按项目规则未编译/执行。guvcview本机build/install及独立USB报文模拟测试已通过；真实USB控制、曝光效果和云台动作仍待上板验证。


### 29.5 屏幕安装补偿位置调整（2026-12-18，未编译/未上板）

- 用户明确要求adaptor层ISP不再旋转180°；sigma_308_isp创建通道使用rotate_none，镜像/翻转保持关闭。此前公共ISP固定180°的说明由本节替代，录像/UVC获得未做屏幕安装补偿的图像。
- 仅realtime SCL（逻辑实例0、平台Dev0）输出Port1用于预览安装补偿，mirror=true及flip=true；RDMA SCL（实例1、平台Dev1）Port0的录像/UVC分支保持原方向。补偿固定在adaptor，不上移camera/HAL，不修改sv_element。
- SCL初始化时通过sv_port_out公开set_mirror/set_flip接口转发，不能从adaptor直接调用sv_scl受保护的set_outport_mirror/set_outport_flip；在输出尚未使能的前提下保存端口mirror/flip；sv_scl对应setter先保存缓存，再因未使能返回false，此阶段不把它视为硬件已写入。实际enable_out_port统一写入SDK输出参数。stop/start及尺寸重配沿用缓存，deinit后新建时重新设置。
- 不改framebuffer原有横竖屏呈现逻辑；本轮仅静态核对配置位置及git diff --check，按用户规则不编译。需上板验证预览、录像、UVC方向以及旋转/重启后的预览补偿。


### 29.6 云台回头能力（2026-12-18，设备端未编译/未上板）

- 用户要求云台增加回头并接入独立guvcview。HAL新增turn_back及默认false的能力标志；未实现平台返回UNSUPPORTED。App独立命令沿用串行排队、撤销旧摇杆凭据和异步结果，不把机械转动完成当作协议应答。
- 智云参数参考sv_stream_demo/gimbal/gimbal_controller.h的RETURN_HEAD：0xC021/1；回中为同命令/0。适配层复用change_heading_locked：检查初始化/通信/电机状态，先三轴停速，再发送回头，失败尽力清零。仅参考协议，不引入参考应用源码依赖，不自动改变Sensor、ISP或自拍镜像。
- SVC1追加opcode12及flags bit7的turn_back支持标志，已有编号与64字节格式保持；重复请求不再次触发朝向切换。沿用既有XU selector，不修改sv_hal_uvc_configfs.sh。
- guvcview新增“回头 / Turn Back”按钮，根据支持位启用；后台线程仍只发送UVC协议，不直接访问设备App对象。需要先初始化且电机已开启，接收结果与最近执行结果分别显示。旧设备不报告支持时按钮禁用。
- 本次设备文件：hal/hal_gimbal.h；app/gimbal/gimbal_control.h、gimbal_controller.cpp；app/control/application_control.h、application_controller.h/.cpp；hal_adaptor/zhiyun/zhiyun_gimbal.h/.cpp；bsp/308g/gimbal/zhiyun_protocol.h；app/uvc/uvc_controls.cpp；tests/gimbal_controller_test.cpp、zhiyun_gimbal_test.cpp、uvc_controls_test.cpp；本规则文档。
- 本次主机文件：guvcview/sv_uvc_control.h/.c、gui_gtk3_sv_controls.c；tests/sv_uvc_transport_test.c；SV_UVC_CONTROLS.md。主机本机编译安装及传输模拟测试通过；设备只静态检查，新增设备测试源码未编译/执行，回头动作及方向仍待用户上板验证。


## 30. UAC与音频共享设计讨论（2026-12-23，尚未实现）

### 30.1 application_controller模块动态接入：已确认待办

- 用户指出application_controller仅通过构造参数接收各模块控制入口，难以应对运行期间模块能力增加或撤销。本轮先记录问题，不修改构造、模块所有权或现有调用逻辑；不把构造时固定入口作为后续长期约束。
- 后续设计模块注册/撤销时，必须区分入口是否存在、模块是否prepared/running、是否暂时故障。撤销期间先拒绝新提交，处理排队与在途命令，结束回调和数据交付后再释放对象；不能仅替换裸指针或清空shared_ptr就宣称安全。
- 具体接口、所有权、线程同步和撤销后结果查询规则待讨论确认。

### 30.2 音频采集须考虑录像与UAC共用：已确认设计要求

- 用户要求考虑未来录像收音与UAC共用音频采集。音频采集不能封死在UAC业务内部；UAC停流/释放不能中断仍运行的录像音频，反之亦然。
- UAC与camera业务分离；application_controller负责控制与状态入口，PCM数据不经该控制器转发。具体独立audio模块及HAL接口尚未实现。
- 现有第4节与HAL规则禁止同一个node同时归属多个pipeline，不能将MIC节点直接登记到camera和UAC各自的pipeline作为共享方案；std::shared_ptr对象共享不等于硬件准备/运行申请共享。

### 30.3 待确认建议：独立audio模块拥有公共音频pipeline

- 建议MIC采集node只属于audio模块的公共音频pipeline，录像和UAC分别申请音频功能及各自输出分支。camera视频pipeline通过音频业务契约申请/订阅，不登记同一个MIC node。
- 分别管理准备申请与运行申请；首次运行启动采集，最后运行者停止；最后资源申请撤回后释放。单个分支启动失败仅撤回自己的申请，分支停止先结束交付再撤回占用。
- 同一份带时间戳的PCM可由独立消费者共享持有，队列有界；UAC慢/断线不能阻塞录音。不同采样率/声道诉求通过明确协商或各自转换分支处理，禁止静默重配其他消费者；首版格式与转换范围待确认。
- 音视频合成由录像会话协调时间戳、轨道及失败回退，不由UAC或MIC驱动承担。当前原始视频码流文件不能直接追加PCM当作带声音录像，需要另行选择音频编码与封装。
- 本节为讨论建议，不是已确认实现方案；本轮仅更新此规则文档，无代码修改、编译或运行验证。


## 31. App持有pipeline与service职责调整：已确认方向（2026-12-23确认，分阶段实现中）

### 31.1 所有权及创建职责

- 用户确认App创建并持有pipeline，将按业务使用pipeline的权限提供给cameraservice、uvcservice、uacservice等；各service通过pipeline实现业务，不再由camera私有持有公共pipeline。功能级准备、运行与释放仍独立，不能因共用pipeline而整图启停或清理其他service的申请。
- 用户进一步明确：service提出业务需求后，具体需要申请哪些节点（Sensor/ISP/SCL等）及链路组织的决策由pipeline承担，不能仅把factory调用封装一下却继续由camera/service逐个决定全部节点。
- factory保持独立，负责具体Create及平台实现选择，是HAL架构基础。本次方向不取消、不合并factory，不将具体adaptor构造写入通用pipeline。
- 业务需求如何表示、pipeline如何选择节点组合、平台差异如何通过backend/配置等方式表达，属于后续接口设计，尚未确定；不能将待选实现方式写成已批准接口。通用HAL不直接依赖SigmaStar类型的规则保持。

### 31.2 camera拆分及音频共享

- 原camera面向上层的相机业务交给cameraservice，UVC业务交给uvcservice；原camera内节点组合/申请组织迁入pipeline，具体对象创建仍委托factory。
- UAC与camera保持业务独立；未来录像和UAC的公共MIC采集在同一pipeline内按功能共享，保留节点/连接的准备申请与运行申请分别管理的规则。
- 第30.3节“独立audio模块拥有公共音频pipeline”为此前待确认建议，不作为本次实施依据；本次确认方向为App持有并授权公共pipeline。是否还需音频业务辅助模块须后续细化，不能另建跨pipeline共享同一MIC节点的方案。
- 现有UVC框架prepare不预选视频尺寸、不锁Sensor的语义保留；UAC框架准备与实际音频采集也须区分，具体接口待设计。

### 31.3 明确保留的待办及实施边界

- 用户同意引用计数不能解决共享配置冲突，但完整跨service业务协调本轮暂不实现，保留后续设计。延后不意味着允许静默重配/停止其他运行功能，现有互斥和拒绝不兼容请求的保护不能在拆分时移除。
- application_controller运行期间增加、撤销模块能力同样保留待办，本轮不改其注册、所有权与撤销机制。
- 2026-12-24用户确认纳入分阶段计划：先固定基线，再迁移pipeline所有权、增加需求/链路组织入口、拆分UVC业务，稳定后接入音频/UAC及录像音频共享；每阶段独立验证。计划见[Service与Pipeline重构计划](/home/sunxilong/work/tftp/my_doc/my_documents/sx_works/2026-12-24-sv_hal-Service与Pipeline重构计划.md)，包含T1配置冲突协调、T2动态模块接入/撤销等完整待办。具体新接口仍待细化，计划登记不代表已执行重构。
- 本轮仅记录确认结果，修改本规则文档；未修改代码、编译或运行测试。


### 31.4 P0源码基线盘点与P1所有权迁移（2026-12-24，用户确认编译通过，上板待验收）

- 用户同意开始分阶段实施。本轮完成P0源码/历史反馈盘点，P1代码已写入；后续用户反馈编译通过，软件测试执行及板端验收尚无反馈，不能将计划状态写成全面验收通过。P2至P5不在本轮实现。
- App main先创建factory，再创建公共pipeline并显式init，最后构造camera(factory,pipeline)。camera改为借用不可换绑的非拥有指针；factory及pipeline必须覆盖camera寿命。camera不再创建backend、创建/销毁或init/deinit公共pipeline；原ensurePipeline改为只读checkPipelineReady，App未初始化时prepare返回INVALID_STATE。
- pipeline新增加锁的is_initialized只读查询，仅表示图自身的初始化状态，不代表feature就绪、硬件可用或资源已预留。
- P1暂不拆camera业务，camera::deinit仍撤回本模块preview/recording/uvc，保留既有接管/恢复和线程，不整图关闭其他feature。后续P3才把uvc业务交给独立service。
- 正常退出保持协议停止/回调解除→测试清理→App/controller关闭→camera停止/释放→App pipeline.deinit；失败仍返回非零，析构尽力重试。声明顺序保证异常展开camera先于pipeline析构，factory最后析构。
- configureSclOutputPort、预览/录像重配及UVC准备中保存的SCL恢复回调不再捕获camera::this，改为捕获公共pipeline地址和节点；restoreSclOutputPortConfig为静态函数并显式接收pipeline。保留回调可在camera析构后由App/pipeline重试。同步创建/准备回调暂仍允许捕获this，不存储到后续生命周期。
- 更新既有camera_lifecycle/camera_controller测试所有真实camera构造，显式创建初始化pipeline；新增源码覆盖未init拒绝、camera反复使用、其他feature继续运行、camera析构失败后的SCL恢复（含方向重配替换后的回调）。按用户规则未编译/执行这些测试。
- P0详细行为/线程/状态/异常对应表、本轮文件与验收清单见[重构计划第10节](/home/sunxilong/work/tftp/my_doc/my_documents/sx_works/2026-12-24-sv_hal-Service与Pipeline重构计划.md)。T1完整冲突协调、T2动态模块注册/撤销及T3至T7待办继续保留。

- P1用户编译反馈后的P2预览接口草案见[重构计划第11节](/home/sunxilong/work/tftp/my_doc/my_documents/sx_works/2026-12-24-sv_hal-Service与Pipeline重构计划.md)。草案建议分开解析需求、既有业务许可、执行准备，节点组合留在pipeline侧且保留独立factory；具体上下文及接口尚待审阅，本轮没有P2代码实现。


### 31.5 P2预览需求解析与链路迁移子步骤（2026-12-24，未编译/未上板）

- 用户同意“pipeline解析预览需求→camera保留原录像预热协调→pipeline通过factory执行准备”的具体边界。本轮只迁移预览准备；P2录像/UVC节点编排及P3 service拆分尚未实施，P1仅获用户编译通过反馈。
- HAL新增preview_request（初始源规格、显示能力缺失时的输出基线、是否保持当前源）、不可复制的preview_preparation及preview_result。service不提供Sensor/ISP/SCL节点清单或端口；上下文只公开目标source规格，不暴露暂存node。
- pipeline::resolve_preview在控制互斥下查询factory/节点/屏幕方向，暂存未初始化Display，既不登记feature也不init媒体节点；factory保持独立。外部查询/创建和暂存对象销毁不持pipeline状态锁，避免回调重入查询死锁。
- camera::preparePreview仍检查原业务状态，调用resolve_preview，随后coordinatePreviewPreparation保留原优先级与失败恢复快照，再调用prepare_preview。成功后才更新预览输出和释放基线；失败仍查询/重试原feature清理与旧录像预热恢复。
- prepare_preview消费一次性上下文，检查所属pipeline、调用线程、源对象身份及规格；中途公共源替换或原本无源却出现新源时返回WOULD_BLOCK。业务协调允许重配同一个源；preserve_source下额外拒绝源规格变化，不静默修改运行编码源。
- HAL内部hal_pipeline_preview.cpp组织现有Sensor→ISP→SCL→Display逻辑链路，先设置Sensor模式后init、连接上游后查询SCL能力、复查屏幕方向、登记可撤回配置、初始化Display并连接。此子步骤采用当前逻辑角色/端口约定，并非已实现任意拓扑自动规划；具体硬件映射/支持仍交adaptor/factory。
- 通用传感器选择、预览几何和SCL配置key/apply/restore分别提取至hal_sensor_mode_selection.h、hal_preview_geometry.h、hal_scl_configuration.h。App的旧sensor_mode_selection.h转发通用函数，录像/UVC及动态重配暂保留原接口，避免算法复制和HAL反向包含App。
- camera原selectPreviewPreparation/preparePreviewResources及无调用的configurePreviewOutput移除；factory Create实现、硬件方向补偿、App命令和feature名不变。SDK递归收集HAL新文件；CMake显式camera测试目标增加hal_pipeline_preview.cpp。
- 新增pipeline预览测试源码复用camera_lifecycle的软件factory，覆盖不初始化解析、查询Display复用、上下文一次性/同图/同线程、源过期、保持源的等比显示、晚失败和延后清理、方向变化。继承P1析构后恢复测试；尚未编译或运行。
- 静态差异、依赖和算法源码比较通过；当前P2预览代码尚未用户编译/上板，不能沿用P1编译结果。完整跨service冲突协调和动态模块注册/撤销等待办不变。详情见[重构计划第12节](/home/sunxilong/work/tftp/my_doc/my_documents/sx_works/2026-12-24-sv_hal-Service与Pipeline重构计划.md)。


### 31.6 SDK可选功能切换的增量构建修复（2026-12-24，未实际编译）

- 用户在UVC开启后切为仅Web（WEB=1/HID=0/UVC=0），链接仍从main/factory对象引用uvc_service、uvc_runtime及UVC adaptor。源码已有条件宏保护，SDK按开关正确排除UVC实现；根因是公共compile.mk仅跟踪源码/头文件时间戳，不跟踪编译宏变化，复用了UVC=1的旧对象。读取现有对象符号表可见残留UVC未定义引用，不是新的预览规划接口缺少实现。
- hal_demo2.mk新增按ARCH区分的.hal_build_config配置依赖，记录HAL_PLATFORM/WEB/HID/UVC；内容变化更新mtime，当前选入的本应用C/C++对象依赖它，开关来回切换均触发重编译，配置不变不重复编译。首次没有配置文件也会重编译旧对象。辅助规则恢复包含前的默认Make目标，不改公共SDK、不清理其他应用；同工作目录不同配置不可并发构建。
- hal_build.sh位于sample_code根目录：保留用户仅Web默认，支持环境变量覆盖，按脚本所在目录执行；set -euo pipefail及工具/产物检查确保make/objcopy/strip失败后停止，不再误处理旧产物或继续输出部署成功。仍使用原工具链和copy_file，不执行脚本自动切换USB/网络。
- Web operation_name补齐UVC/曝光六个App枚举，只修复状态名称映射及-Wswitch警告，不增加HTTP命令或UI操作。
- tests/build_switch_test.py在临时目录使用占位源码、touch-only Make规则和模拟make/objcopy/strip/copy_file，验证UVC→Web→UVC、HID、配置不变、默认目标及$<语义、失败不部署。模拟通过；没有调用SDK Makefile或编译器，没有修改实际对象/部署产物。真实Docker编译和链接仍待用户复验，P2不能标为验收通过。


### 31.7 P2录像准备需求与链路迁移（2026-12-24，用户Web测试通过，UVC待验证）

- 用户在前一轮预览迁移及构建开关修复后反馈“测试通过，可以继续”，未逐项列明用例范围；记录为此前步骤的用户反馈，不扩大为本轮录像迁移、全部开关或失败路径已验收。
- 新增recording_pipeline_request、一次性recording_preparation及recording_pipeline_result；pipeline::resolve_recording负责查询源/方向/候选及目标预览几何，不init节点或登记feature；camera保留原业务许可和预览源恢复，再由prepare_recording通过recording feature组织Sensor→ISP→SCL→VENC→BITSTREAM_SINK。
- 原用户意图入口先核对方向/候选，再协调预览源；最终选择仍在SCL绑定后复查真实能力/方向。确定配置与UVC失败恢复不套推荐规格列表，可指定原源。camera仅在准备成功后发布编码结果及释放基线，文件路径/start/stop/release代码保持。
- 通用video_encode_request和纯规格选择函数迁入hal_video_selection.h，App旧名称保留别名/转发；六个函数体经标识符规范化比较与原版一致。factory独立不变，HAL不反向包含App或平台头。类型实现位置变化需重建，不承诺外部二进制ABI不变。
- hal_video_resources.h共用源及普通节点申请；hal_scl_configuration.h补共用可撤回配置，预览准备使用同一工具。恢复回调不捕获camera/context/request；上下文需同图/同线程、单次消费，失败亦消费。resolve查询与暂存对象销毁不持状态锁，既有App串行控制及feature失败清理语义保留。
- camera旧录像准备节点编排/创建/选择入口移除；动态源重配及UVC媒体编排仍保留待后续迁移。选择入口catch显式置失败，避免解析成功后的创建异常被误当成成功；新增源码覆盖晚失败、异常恢复、旧配置兼容、上下文及共享预览隔离，尚未编译/执行。
- 本轮静态差异/依赖/算法比较通过；build_switch_test.py隔离模拟重新通过，未调用编译器或实际SDK构建/部署。CMake两个真实camera测试目标补录像pipeline实现；用户仍需Docker编译、录像与UVC失败恢复及横竖屏回归。详细文件清单和验收见[重构计划第14节](/home/sunxilong/work/tftp/my_doc/my_documents/sx_works/2026-12-24-sv_hal-Service与Pipeline重构计划.md)。T1共享配置冲突、T2动态模块接入/撤销和音频待办继续保留。

- 后续用户明确RNDIS与UVC互斥、Web依赖RNDIS，暂缓UVC测试；随后反馈“web测试通过”。本轮录像迁移记为RNDIS＋Web模式用户测试通过，不推定具体未报告用例、C++自动化测试或故障注入已执行。UVC拉流、预热接管、启动失败恢复及UVC配置回归仍未验证，后续单独切换USB模式测试，不要求同时测试两种模式。此反馈更新本节交付时待验收状态，助手仍未编译或操作板端。


### 31.8 P2 UVC媒体准备节点编排迁移（2026-12-24，用户Web验证通过，UVC实测暂缓）

- 用户在Web录像测试通过后同意继续，本轮只迁移UVC主机选定规格后的媒体准备；不改USB框架prepare、不注册新回调、不拆service、不接音频。uvc_service框架prepared不选尺寸/不锁Sensor的语义保留，USB回调仍通过App队列进入camera。
- 新增hal_pipeline_uvc.h/.cpp的resolve_uvc_stream、一次性uvc_stream_preparation及prepare_uvc_stream。先校验sink/VENC/候选/Sensor，App按旧规则撤回未运行录像及协调预览后，由pipeline经独立factory组织Sensor→ISP→SCL→VENC→UVC_SINK，prepare不start。主机宽高和格式保持，不能按屏幕交换。
- UVC预检必须发生在释放旧录像之前；仅录像预热时正常撤回也会移除Sensor，因此prepare允许当前无源时按目标新建。有源时要求原观察对象，拒绝中途新出现/替换的源；录像feature未撤回则拒绝实际准备，不自行停止录像。完整业务配置冲突仍为T1待办。
- 源/编码比例及帧率检查从camera::applyRecordingSclOutput提取至hal_scl_configuration.h::apply_video_encoding_output，camera动态重配保留转发。SCL恢复继续使用相同key，保存回调只捕获图/节点/配置，不捕获camera/context；resolve查询及查询对象销毁不持状态锁。
- 删除camera旧UVC规格/节点创建和prepareUvcResources，以及已无调用的acquireCameraNode/createCameraSensor/acquireCameraSensor和m_uvc_encoder缓存。camera原接管快照、恢复、启停、关键帧和停流后预览恢复主体未改；录像动态重配及service拆分仍未迁移，不能称P2整体验收。
- 两个CMake真实camera测试目标增加新HAL实现；生产递归收集，只有通用媒体编排常驻，不引入USB平台依赖。既有lifecycle测试主体保留，新增上下文、预检/互斥、旧源撤回/换源、H264/MJPEG、主机竖向尺寸、输入比例、晚失败和延后清理测试源码，尚未编译/运行。
- 静态比较确认原UVC选择算法、SCL校验、UVC恢复/启停、录像准备/启停和USB框架服务未改变对应语义；git diff --check及build_switch_test.py隔离模拟通过，没有编译/部署/上板。UVC实测按用户安排另行切换USB模式，不能用Web通过替代，不要求RNDIS与UVC同时测试。完整文件清单、风险和接手入口见[重构计划第15节](/home/sunxilong/work/tftp/my_doc/my_documents/sx_works/2026-12-24-sv_hal-Service与Pipeline重构计划.md)。T1/T2及音频待办继续保留。


- 31.8后续验收反馈：用户确认“web验证通过，可以继续”。只记为UVC媒体编排迁移后的RNDIS＋Web回归通过，不推定实际UVC流、USB重连/接管恢复或全部C++测试通过；UVC实测仍按用户要求暂缓。

### 31.9 P2视频动态重配编排迁移（2026-12-24，未编译/未上板）

- 延续已确认职责，本轮将camera中Sensor/SCL/编码器动态重配计划组织迁入pipeline，再进行后续service拆分。camera保留屏幕方向/录像运行许可、协调快照、业务状态和自动重试屏障；UVC框架prepared不选尺寸及录像运行冻结源的规则不变。
- 新增hal_pipeline_video_reconfiguration.h/.cpp与pipeline::reconfigure_video，接收目标源、参与的preview/recording配置意图及初始释放基线，不接收节点/端口/业务回调。保留原推荐规格选择、显式意图和确定配置恢复语义，成功才返回encoder。
- 需求查询/生成计划和执行事务保持一次控制权，外部设备查询时释放状态mutex；计划在锁外析构。旧reconfigure_features公开入口与新需求入口共用reconfigure_features_inner，原校验/执行/失败恢复/提交主体保持，不递归获取控制权。保存回调不捕获camera/局部需求。
- result.execution_attempted区分需求预检拒绝和已交给原事务入口（包括该入口预检），不代表已实际停流。camera保留原错误屏障策略，能力选择失败不伪装成已执行失败；录像运行/异常不能参与预热重配，共享使用者遗漏仍由原事务拒绝。
- 删除camera旧appendRecordingReconfiguration及Sensor/预览/编码器和SCL恢复转发回调；camera仅构造按值需求和更新成功配置。原UVC文件、业务快照/恢复、文件命名/录像启停未改；释放基线仍是首次prepare前配置，不替换成中间配置。
- 两个CMake真实camera测试目标增加新HAL实现；新增直接pipeline重配测试源码覆盖联合预热、计划拒绝、失败回退、保留恢复回调、查询重入、表外确定编码和录像独立重配，尚未编译/执行。静态比较及git diff --check、build_switch_test.py隔离模拟通过，未调用编译器或SDK部署。
- 本轮需Docker编译和Web横竖屏/录像预热回归；UVC实际测试继续暂缓。完整文件清单与验收见[重构计划第16节](/home/sunxilong/work/tftp/my_doc/my_documents/sx_works/2026-12-24-sv_hal-Service与Pipeline重构计划.md)。service拆分、T1完整配置协调、T2动态模块注册/撤销及音频待办未实现。


### 31.10 P3业务拆分已确认职责与第一步分离（2026-12-24，未编译/未上板）

- 用户确认camera_service管理预览/录像/ISP，uvc_service管理USB框架及本次视频流，App视频协调模块承接原互斥、接管、失败恢复与停流后预览恢复；pipeline组织节点配置、factory独立。现有UVC回调/等待最终作为uvc_service内部协议适配部分，仍经App队列控制媒体，不让USB线程直接调用业务。
- 用户同意分两步：先分离流状态与协调状态、保留旧入口转发；再调整App分发和独立service组装。本轮只实施第一步，不做新的完整冲突协商，不改Web字段或USB协议。
- 新增app/video/uvc_stream_session.h/.cpp，持有本次uvc feature的ready/failed/协商配置，借用factory/pipeline；负责resolve/prepare/start/release资源及关键帧，不依赖camera或USB服务，不建线程。release_resources不提前清空原事务逻辑状态；完整协调完成时由coordinator在原位置清理缓存。
- 新增app/video/video_coordinator.h/.cpp，迁入原camera_uvc的接管/恢复及快照。camera原m_uvc_*移除，原入口收为短转发，getStatus合并相同兼容字段。媒体已释放但录像恢复失败时，pending屏障和原协商配置仍保留，不能丢失后续重试所需信息。
- 本阶段camera兼容持有coordinator，后者内部持有流组件，通过明确过渡friend访问旧camera业务能力；这是分步实现，后续应改由App显式组装并收窄接口，不作为最终服务互相访问私有字段的设计。构造不访问设备；组件析构不回调camera，正常/失败清理沿用camera原deinit顺序及pipeline遗留记录。
- main、camera_controller、USB框架及控制协议源码未改；CMake两个真实camera测试目标补新实现，生产/SDK递归收集app/video，仅Web也能链接，不引入USB平台库。新增独立流组件与失败恢复兼容状态测试源码，原lifecycle主体保留。
- 规范化源码比较、依赖/状态引用及git diff --check通过；build_switch_test.py隔离模拟通过。未编译/运行C++测试或上板；用户原暂存区字节保持，未git add/commit/push。上一轮动态重配也未收到新验证反馈，本轮需Docker/Web回归，UVC实测按用户安排暂缓。完整文件和接手入口见[重构计划第17节](/home/sunxilong/work/tftp/my_doc/my_documents/sx_works/2026-12-24-sv_hal-Service与Pipeline重构计划.md)。T1完整配置协调、T2动态模块注册/撤销及音频待办保留。


### 31.11 P3第二步：App独立组装及业务分发（2026-12-24，未编译/未上板）

- 31.10之后用户反馈“测试通过”，未列具体范围；仅记第一步用户验收反馈，不推定动态重配全部用例或UVC实测通过。随后用户授权本步：App独立持有camera_service、uvc_service及video_coordinator；camera旧UVC转发、m_video和过渡friend移除。历史章节的旧路径/所有权以本节更新为准。
- camera_service仅管理预览/录像/ISP，借用factory/pipeline；videoState按值提供业务快照，明确的预览重配/录像恢复接口替代私有访问。UVC资源占用/pending许可由coordinator执行，调用camera业务控制必须保持原App线程串行；禁止通过直接调用service绕开跨业务许可。
- uvc_service独立持有媒体session和可选uvc_protocol；原USB类改名uvc_protocol_adapter，保留AE/XU、回调/等待/超时/tick。prepareUvc(application,path)在App就绪后创建内部协议，只准备框架，不选择规格/申请媒体；固定的协议创建工具不代表T2动态模块注册已实现。Web-only保持无平台USB依赖。
- coordinator借用两个service/pipeline，保持旧互斥、预热接管、恢复及停流后方向恢复；媒体资源release不提前清空事务缓存，完整恢复成功才清理。camera_controller保持原队列/线程/会话与状态协议，ISP/能力查询交camera_service，跨业务交coordinator，关键帧交UVC服务；coordinator合并状态。
- main顺序factory→pipeline→两service→coordinator→controller→application→uvc_protocol_scope→协议前端；逆序析构。正常退出先协议release成功再dismiss scope；异常时scope在App存活期间beginRelease归还控制权，再abort唤醒并结束平台回调。adapter析构abort不访问App，coordinator析构清媒体要求两service/pipeline仍存活。release失败必须反馈，不能宣称平台已释放。
- CMake显式测试源同步改名/补业务服务；SDK递归收集通用服务。../hal_demo2.mk为-MM遗留.d中的两个已删除头增加空规则，允许旧对象重新生成依赖，不重建旧接口。隔离模拟覆盖开关和旧头依赖，未运行SDK构建。
- 新增独立服务释放、延后协议组装、正常/异常scope顺序及App析构后adapter清理测试源码；既有lifecycle断言保留。静态方法/队列/协议比较、19文件语法解析、build_switch_test.py隔离模拟及git diff --check通过；未编译、未执行C++测试、未部署/上板。用户index保持，未add/commit/push。
- 本轮待用户Docker/Web回归；UVC实测按既有安排暂缓，Web不能替代。完整文件清单、边界与接手指南见[重构计划第18节](/home/sunxilong/work/tftp/my_doc/my_documents/sx_works/2026-12-24-sv_hal-Service与Pipeline重构计划.md)。T1配置冲突、T2动态模块接入/撤销及音频/UAC待办继续保留。


### 31.12 P4首版UAC接入（2026-12-24，未编译/未上板）

- 用户同意继续UAC首版并接入hal_build.sh、gadget脚本和构建配置。本轮实现MIC→PC通路，App独立持有uac_service，共用原pipeline；camera/UVC及原视频队列实现保持。P3第二步尚无用户编译/上板反馈，不能据授权推定验收通过。
- 新增HAL音频规格、采集/sink节点及uac_device通知接口，音频元数据独立于视频宽高。pipeline::prepare_uac组织audio_capture→uac_sink，经独立factory创建；同格式源可复用，格式冲突拒绝，不做T1自动协商。prepare_feature_inner仅抽取原事务主体，音频需求在一次控制权内完成兼容检查与申请。
- 固定48kHz、PCM S16_LE，默认双声道，可用SV_HAL_UAC_CHANNELS=1/2统一配置；实际声道/接线待验收。BSP参考公共sv_audio_dev的I2S_A设备0/组0，保留379G两个interface绑定修复，未照搬SDK demo的ADC_AB。prepare不使能采集，start才Enable及启动单读线程；Read有限超时，消费者只同步短交付。
- UAC平台线程发现gadget声卡并读取PCM Playback Rate，通过App提交队列通知主线程启停feature；回调不直接操作pipeline/MIC。该厂商mixer表示主机活动的机制及与UVC端点共存尚待实测。USB数据采用有界队列（8包、每包最多8192字节、另有一包在途），满丢最旧并计数；非阻塞ALSA写检查部分写结果。sink stop等待当前写返回；App和pipeline不搬运PCM。
- application_controller初始构造可选借用uac_control，新增UAC提交/结果/状态，默认无模块UNSUPPORTED；动态注册/撤销仍保留T2。uac_service::tick在main控制线程执行媒体；closing先取消排队请求并唤醒回调，再request_release/join，最后撤回feature。scope在application之后声明，异常退出也先结束USB回调。
- SV_HAL_ENABLE_UAC默认0，SDK/CMake排除关闭时的平台音频源码；打开依赖公共SDK ALSA基础实现和mi_ai，不编译公共ss_uac.c、不依赖其他应用。配置stamp含uac。hal_build.sh透传开关，仍不自动执行/部署USB脚本。gadget脚本无参数保持纯UVC，新增uvc-uac/uac模式、MIC方向和声道校验；必须更新板端脚本后独立配置。
- 本轮静态语法/路径/差异/脚本检查及build_switch、configfs临时文件模拟通过；软件测试源码覆盖App分发、生命周期、共享隔离、失败清理、退出与队列容量，但未编译/执行。未编译SDK、未部署、未产生录音、未操作板端USB，不能称PC已经识别或录音成功。
- 完整文件清单、构建命令、板端/PC测试和风险见[重构计划第19节](/home/sunxilong/work/tftp/my_doc/my_documents/sx_works/2026-12-24-sv_hal-Service与Pipeline重构计划.md)。首版不提供扬声器、共享MIC音量控制、重采样、录像音轨及同步；T1/T2和其余音频待办继续保留。


### 31.13 V03内置MIC与UAC配置对齐（2026-12-24，未编译/未上板验证本次修改）

- 用户确认板端hardware_version为3，并授权修改本地代码。已有日志证实旧版48kHz的UAC枚举、MIC读取及ALSA提交计数增长，但录音无声；计数不证明样本有有效幅度。源码对比发现原camera_data_pipe实际使用sv_audio_in_mic的DMIC_A_01，而31.12误参考通用sv_audio_dev的I2S_A。接口选择错误已确认，是否是无声的全部原因仍须实测。
- 当前V03通路改为DMIC_A_01、16kHz、默认双声道/S16_LE、1024采样点、输出深度8/16，接口增益3/3、数字增益-3dB（-24 step）；删除I2S时钟与双I2S接口配置。保持prepare不Enable、start才Enable的业务语义，不复制原APC降噪或改原应用/公共库。
- HAL的kUacSampleRate及合法性检查、USB脚本p/c_srate同步为16000，旧48kHz请求拒绝，不进行隐式重采样；runtime按实际配置打印等待日志。读取有限超时调整为100ms，覆盖16kHz下1024点的64ms周期；不使用无限阻塞。
- MIC准备日志打印接口、采样率、声道、周期、深度、接口/数字增益及读取超时。PCM levels每两秒统计该窗口的各声道绝对峰值（包含-32768）和非零采样数，数据只读，不保存音频文件。全零可帮助定位原始采集静音，非零不等于声学效果已验收。
- 更新uac_configfs_test.py验证临时属性文件的p/c_srate=16000，uac_service_test.cpp补默认16kHz和拒绝48kHz的测试源码；C++测试未编译/执行。需用户Docker编译部署新程序及项目USB脚本，重新运行uvc-uac使PC重新枚举，再用16kHz录音；仅改PC arecord参数不能修改板端采集，原版gadget脚本若仍声明48kHz也不能替代新版项目脚本。
- 本节更新31.12的旧I2S/48kHz实现说明；仅针对本次已确认V03配置，不声明V04硬件选择或通用重采样已支持。未执行编译、git add/commit/push或板端操作，无声是否消除仍待用户反馈。

### 31.14 USB配置脚本失败检查（2026-12-24，未上板验证本次修改）

- 用户授权修补sv_hal_uvc_configfs.sh：关键创建/属性写入/链接/清理命令失败立即退出，函数直接调用，避免if/||抑制函数体的set-e；保持现有UVC格式与UAC16kHz参数。
- 正在使用video0或ttyGS0时拒绝重新配置；复用已挂载configfs，不再整体umount；仅在旧UDC非空时解绑并回读确认，允许未绑定残留重试；旧链接按实际符号链接清理，UVC格式帧目录逐项检查，允许上次中途失败留下空格式目录后重试。
- 绑定前检查请求的UVC/UAC链接存在及UAC采样率/声道/位宽/关闭扬声器方向；空或多个UDC拒绝，绑定后回读确认，不一致时尝试解除绑定并报错。成功日志只表示控制器绑定，不宣称PC已经完成枚举。
- tests/uac_configfs_test.py增加整脚本临时文件模拟，覆盖正常路径、十项注入失败（UVC创建/属性/链接、UAC链接、挂载/清理、无或多个UDC、采样率/绑定回读错误）及六种空格式目录恢复；不访问真实USB。shell语法和git diff --check通过，实际内核configfs行为及重复执行仍需板端回归。
- 用户此前确认guvcview录制的MKV包含设备音频，当前接受MKV；不将MP4列为当前必须实现项。本轮只修改USB脚本、模拟测试及本规则，不修改音视频采集/编码，不执行编译、git add/commit/push。

### 31.15 App初始化时逐项接入控制能力（2026-12-24，未编译/未上板）

- 用户澄清T2的目的在于未来硬件丢失时的异常保护，并非提供UI自由撤销入口；当前只要求init逐项push支持能力，撤销仅预留。故本步不实现设备丢失事件、运行期替换/撤销、请求代次或自动恢复；完整动态撤销仍为后续待办。
- application_controller改为无参数构造；仅构造线程在start之前调用push_camera(camera_control&)、push_tests(test_control&)、push_uac(uac_control&)、push_gimbal(unique_ptr<hal::gimbal_hal>, timing)，随后start开放请求，再创建/启动协议前端。start只开放App接收，不启动预览、录像、USB或云台电机。
- 相机/测试/UAC沿用借用所有权，寿命覆盖App及所有协议访问；云台沿用内部持有gimbal_controller和HAL设备，push时创建原线程而不是构造App时创建，不顺便迁移所有权或改关闭顺序。push_gimbal参数按值移交，失败也销毁本次设备；空设备应直接不push，显式传空返回INVALID_ARGUMENT。
- 同一借用对象重复push幂等；不同对象覆盖返回RESOURCE_BUSY；start之后、close之后或非构造线程push/start返回INVALID_STATE；已start再次start幂等，close后不可重启。start后集合固定，因此本轮没有旧新模块混用请求号的问题，也不声称已实现请求代次隔离。
- 未start拒绝提交；start时允许部分或无模块。相机未接入返回closed/查询空且state_query_status=UNSUPPORTED，所有操作不可用；测试无模块unavailable/空状态，云台与UAC无模块UNSUPPORTED/不支持快照。协议数据结构、命令编号、原请求队列和历史结果窗口不变；UVC媒体/ISP仍按已有相机命令经相机入口执行，不重复接入USB硬件对象。
- revoke(capability)仅位于具体application_controller的App管理侧，当前无副作用返回CONTROL_UNSUPPORTED，不加入application_control/Web/HID/UVC协议，不接调用方。未来真正实现时须遵守先前约定：运行/排队/执行/清理/独占时返回忙，prepared不阻止撤销；硬件异常通知与入口失效语义另行设计。
- 入口接入和查询取得指针时受App锁保护，查询释放锁后调用下游；不持App锁构造云台（其capabilities查询可能访问外部代码），提交仍只在接收/归还计数时短暂持锁。close保留原先先关闭云台线程再等已接收提交返回的顺序，相机/测试/音频业务仍由main收尾。
- main已使用无参构造→逐项push并检查返回→start→协议准备的顺序；UAC/UVC scope及正常退出顺序保留。application_controller_test迁移原组装并保留原云台/慢测试/关闭并发断言，新增空App、部分接入、重复/覆盖、错误线程、start前后/close后拒绝及撤销无副作用测试源码；尚未编译/执行。
- 本轮修改app/control/application_controller.h/.cpp、app/main.cpp、tests/application_controller_test.cpp及本规则。静态语法解析、原提交计数/云台分发/退出主体比较、构造调用与协议顺序检查、build_switch隔离模拟及git diff --check通过；未编译、未执行C++测试或上板，用户原暂存区保持，未add/commit/push。完整稳定性测试按用户安排留到收尾。


### 31.16 UVC/UAC并行的板端MP4录像（2026-12-24，源码已接入，未编译/未上板）

- 用户确认：录像共享当前UVC的同一VENC及完整编码规格；首版仅H.264，MJPEG录像返回UNSUPPORTED。PC停UVC/断开/换规格先结束旧录像，不自动续录。MIC采集分别短时复制到UAC/录像有界队列，不等待AAC/磁盘；异常不能假报完整录像。此项仅新增UVC运行期间的板端MP4，原独立raw录像路径未改。
- App独立创建board_recording_service，借用factory/pipeline并交video_coordinator协调；相机队列追加start_board_recording/stop_board_recording/query_board_recording，旧枚举编号保持。pipeline::prepare_av_recording复用当前uvc的Sensor/ISP/SCL/VENC引用及连接，获取兼容MIC和新HW_TYPE_AV_RECORDER节点；MIC规格冲突拒绝，不修改共享源。工厂仍独立负责创建。
- 本地controlled_venc通过原sv_element交付前扩展点向encoded_consumer短时复制；独立订阅锁使动态detach等待在途回调结束，旧UVC软件连接不变，不修改公共sv_element。MIC保留MI_AI_Data_t::u64Pts，经receive_pcm_at交付；旧UAC默认转发receive_pcm，仍复制到原队列。
- BSP av_recorder是实际队列/线程模块，mp4_muxer独立负责AnnexB转AVCC、FAAC MPEG4/AAC-LC raw编码及公共libmov写MP4，不依赖sv_stream_demo应用。视频最多60包/16MiB，PCM最多32包/256KiB；满或分配失败关闭入口并报告失败，不静默丢帧伪装完整文件。等首个IDR时保留有界PCM，按采集PTS裁掉视频开始前音频；FAAC首1024 samples的延迟按现有项目经验处理，真实音画同步仍待验收。
- start先排他申请文件并打开写入器，然后导通队列并请求IDR；最长5秒等两路首帧，运行期任一路3秒无新包记超时。stop关闭入口，采集MI_SYS_GetCurPts共同截止点，排空队列、刷新AAC、写尾、检查fflush/fsync/fclose。录制中数据写入.mp4.part，最终.mp4有空占位文件防覆盖；成功后rename替换占位，失败删除空占位并保留.part。单文件上限1.5GiB，超过记失败；首版不自动分段。
- 节点stop只报告线程/资源停止结果，文件失败另存recording_status.error；service::stop向控制命令返回文件错误，service::release在文件失败时仍安全撤回资源。coordinator::releaseUvcStream先release录像，再释放UVC，避免文件错误阻止正常撤回共享源。停止录像不关闭UVC/UAC仍使用的VENC/MIC。
- SVC1现有64字节selector追加13开始、14停止、15只查询缓存；USB线程只异步提交App，开始/停止不等待写盘，不自动重试。13..15的id/completed/result属于相机请求，其他op保持云台编号。flags新增bit8板端录像能力、bit9活跃、bit10正在H.264拉流；48/52/56/60分别为状态枚举、文件错误、视频帧数、AAC帧数。旧客户端忽略尾字段，无需修改USB描述符脚本。App轮询发布工作线程状态，并撤回失败录像残留。
- guvcview的SV Controls新增独立板端开始/停止及状态，每500ms查询；PC原录像保持。旧固件没有bit8时按钮禁用且不发送新状态查询。源码、传输模拟测试、安装二进制位于独立mycode项目；已本机编译安装和ioctl模拟验证，不代表目标板录像验证通过。
- 设备新增共享pipeline和真实队列/工作线程测试源码，扩展XU去重、异步编号、状态字段测试；按规则未编译/执行。SDK构建开关隔离模拟和USB脚本临时文件模拟通过；完整build_switch脚本后半因当前sample_code/hal_build.sh不存在未执行，不能声称全脚本通过。C++只做语法解析/差异/依赖检查，未编译SDK、未部署/上板，不执行add/commit/push。
- 详细计划、文件清单和上板步骤见重构计划第20节。T1完整配置协调、运行期硬件通知/能力撤销及稳定性回归继续保留；不把本次共享路径描述为任意音视频配置协商已经完成。

# sv_hal

面向视频应用的跨平台硬件抽象框架。目标是让应用通过统一接口描述硬件能力和链路关系，把芯片 SDK、硬件绑定方式及必要的软件桥接留在平台实现中。

本文根据 2026-11-30 的代码整理。项目仍处于逐个模块验证的阶段；文中会区分已有实现、上板验证结果和后续设计方向。

## 1. 背景与目标

SEE0115 的 `sv_element` 已经提供了有价值的节点、端口、绑定和图管理能力，但同时深度依赖 SigmaStar SDK。如果业务直接使用这些具体类型，迁移到其他芯片时，业务流程也需要一起移植。

本框架参考 `sv_element` 的设计，将通用业务与平台实现分开：

- App 描述需要哪些能力、如何连接、何时启动和停止。
- HAL 定义通用能力、逻辑端口以及 pipeline 的管理规则。
- HAL adaptor 将 HAL 请求转换成实际平台操作，并组合必要的底层模块。
- BSP 提供真正操作硬件或执行软件处理的能力，可以复用已有框架。

当前优先跑通最小链路，不追求一次覆盖 SEE0115 的所有功能，也不要求为接入 HAL 修改原有 `sv_element`。

## 2. 分层与依赖

```text
App：camera、业务流程
                 │ 使用 HAL 接口
                 ▼
HAL：node / port / pipeline / node_factory / pipeline_backend
                 ▲ 实现接口
                 │
HAL adaptor：test / sigma_308 / hisi
                 │ 调用或组合底层能力
                 ▼
BSP：软件测试节点 / sv_element / 本项目新增的平台节点
                 │
                 ▼
芯片 SDK、驱动或 CPU 算法
```

这是职责关系示意：HAL 不包含具体 adaptor，也不通过芯片名称选择实现。具体对象由构建选中的 adaptor 创建，通过 HAL 接口交给 App 使用。

| 层级 | 负责 | 关键边界 |
| --- | --- | --- |
| App | 创建业务节点、组织 pipeline、管理业务生命周期 | 不包含 `sv_vif`、MI SDK 等平台类型 |
| HAL | 能力契约、端口、拓扑、启停顺序、清理及错误返回 | 不接收、分发或分配图像 buffer |
| HAL adaptor | 能力映射、绑定方式选择、底层模块组合与资源管理 | 一个 HAL 节点可以对应多个 BSP 对象 |
| BSP | 硬件调用、软件处理、取帧、队列、文件写入及显示 | 不需要继承 HAL；由 adaptor 衔接 |

硬件 ISP 和 CPU 算法模块都可以接入这个分层。是否需要取帧、拷贝或线程，由具体实现决定。

## 3. 目录导航

| 目录或文件 | 用途 |
| --- | --- |
| `app/main.cpp` | 创建工厂和 camera，等待退出信号，执行清理 |
| `app/camera/camera.h/.cpp` | `sx_app::camera`，维护预览 pipeline |
| `app/demo.cpp` | 早期软件链路示例，当前 main 不调用它 |
| `hal/` | 平台无关的能力和链路管理接口 |
| `hal_adaptor/test/` | 软件测试平台适配 |
| `hal_adaptor/sigma/` | `sigma_308` 平台适配及执行 backend |
| `hal_adaptor/hisi/` | 工厂占位，尚无真实硬件节点 |
| `bsp/test/` | 软件 Sensor、ISP、SCL、文件节点 |
| `bsp/308g/` | 308G 本地补充模块：NV12 pull、framebuffer 及复用源码入口 |
| `custom_protocols/` | App 与 adaptor 约定的定制控制协议示例 |
| `tests/` | pipeline 生命周期、端口查询、camera 和软件 BSP 测试 |
| `CMakeLists.txt`、`sxl_build.sh` | CMake 构建与平台选择 |
| `../hal_demo2.mk`、`../dep.mk` | SEE0115 SDK 的应用构建入口，位于本仓库外 |

308G 实现依赖 SDK 中的 `libraries/sv/svel`、`libraries/sv/svbs` 及平台 SDK；ISP 调参、校准和颜色转换代码在 `bsp/308g` 内独立维护，不依赖 `sv_stream_demo` 应用源码。板端仍需对应的 IQ 文件、校准数据和设备。

## 4. HAL 的核心对象

### 4.1 节点与通用能力

`hal/hal_base_node.h` 中的 `hal::node` 定义 `init/deinit/start/stop/pause/resume`、端口访问、媒体信息查询和定制控制入口。`connect_next/disconnect_next` 是供 pipeline 调用的受保护接口，由 adaptor 实现实际绑定。

Sensor、ISP、SCL、文件保存和 framebuffer 分别由 `hal_sensor`、`hal_isp`、`hal_scl`、`hal_frame_sink`、`hal_linux_fb` 表达。其中 framebuffer 是独立节点，并未继承文件保存节点；目前也没有额外的统一 sink 基类。

通用能力应使用明确接口，例如 Sensor 的 `set_exposure/get_exposure`，曝光时间单位为微秒。现阶段 ISP 和 SCL 主要定义类型与生命周期，尚未提供完整的滤镜、缩放、裁剪等公共配置接口。

HAL 不统一规定 Sensor、ISP、SCL 和 fb 的端口数量，由 adaptor 根据实际实现传入。当前文件保存抽象仍固定为一个输入、零个输出，这是已有接口的具体约束。

### 4.2 端口与媒体信息

`hal_node_port_in` 和 `hal_node_port_out` 是逻辑连接端点，包含所属节点及端口编号，生命周期属于节点。端口不承担帧回调或 buffer 传递。

通过 `port->get_media_info(info)` 查询 `hal::media_info`：

- 图像宽、高；
- HAL 自己定义的像素格式，目前包括 UNKNOWN、I420、NV12；
- 有理数帧率 `fps_num / fps_den`。

查询由端口委托给所属节点，再由 adaptor 获取实际信息。尚未初始化、尚未绑定或能力不支持时，查询可以失败，调用者必须检查返回值。

**输入与输出媒体信息分别定义。** 输入描述接收到的数据，输出描述节点处理后的数据。ISP 可以把 RAW 转成 YUV，SCL 可以改变尺寸，不能把所有输出都机械地当作上游信息的透传。当前 HAL 格式枚举尚未覆盖 RAW，308G 的相关查询不能视为完整的格式描述能力。

### 4.3 pipeline 与拓扑

`hal::pipeline` 使用 `m_nodes` 保存名称与节点实例，使用 `m_edges` 显式保存端口连接关系。`order()` 基于这些边统计入度并进行拓扑排序；入度用于排序，不替代连接记录。

当前规则：

- 名称不能为空，pipeline 内名称唯一。
- 同一个节点实例只登记到一个 pipeline，不支持跨 pipeline 共享节点。
- 输入口只能连接一个上游，输出口可表达多个下游；实际绑定能否成功由 adaptor/BSP 决定。
- 禁止自连接及有向环。
- 控制操作由调用方串行执行；运行中不允许修改连接。

HAL 可以表达分支，但不承诺任意硬件组合都能绑定成功。端口、格式和绑定模式不兼容时，应返回错误，不能静默假装已连接。

## 5. 生命周期与资源归属

正常使用顺序可从 `app/camera/camera.cpp` 的 `init_preview_part()` 阅读：

1. 外部创建工厂，工厂生命周期覆盖 camera。
2. camera 创建 pipeline，调用 pipeline 自身的 `init()`。
3. 工厂创建节点，调用节点 `init()`，成功后 `add_node(name, node)` 登记。
4. 取得输入、输出端口，通过 `pipeline.connect()` 建立连接。
5. `pipeline.start()` 按下游到上游顺序启动，先准备消费者，再启动生产者。
6. `pipeline.stop()` 按上游到下游顺序停止，让生产者退出，再处理下游剩余数据。
7. `pipeline.clear_nodes()` 集中停止、拆链、反初始化节点并清空登记。
8. `pipeline.deinit()` 释放 pipeline 自身状态。

**pipeline 的 `init/deinit` 与节点的 `init/deinit` 是两套职责。** `pipeline.deinit()` 不代替 `clear_nodes()`：它要求已停止且连接已拆除，不负责反初始化节点，也不自动清空节点列表。

`clear_nodes()` 的清理顺序是：停止所有节点 → 从下游向上游拆链 → 从下游向上游调用节点 `deinit()` → 删除登记。`m_cleanup_order` 保存清理前的顺序；清理失败时保留剩余状态，允许重试，并禁止重新添加节点或启动。启动中途失败时，也会尝试停止已经启动的节点。

`m_initialized` 表示 pipeline 自身已初始化，`m_running` 表示运行状态或仍需停止的状态。析构只作为尽力清理的兜底，正常业务应显式调用清理方法并检查返回值。

当前代码已提供停止状态下的 `disconnect()`，但尚未形成运行时增删支路的完整机制。`remove_node()` 仅在 pipeline 未初始化等条件满足时移除登记，不等于自动停止并释放节点。子 pipeline、跨 pipeline 共享节点和引用计数式启停管理均未实现。

## 6. 可选的平台执行 backend

一些 BSP 的节点不能直接从外部启停，例如原有 `sv_element` 将相关操作交给 `sv_graph`。为适配这些实现，工厂可提供 `hal::pipeline_backend`。

```text
pipeline 决定顺序和状态
    ├─ 有 backend：backend.start_node / stop_node
    └─ 无 backend：node.start / stop
```

backend 只执行指定节点的启停，不管理 HAL 拓扑、不持有 HAL 节点引用，也不接管绑定、节点初始化及反初始化。有 backend 时，执行失败不会自动改走无 backend 的路径。

308G 的 `sigma_308_pipeline_backend` 持有 `sigma_308_element_control`。后者的私有实现继承 `sv_graph`，借用已有 `start_inner/stop_inner` 的访问权限，**不向 sv_graph 登记 element**。这样 HAL pipeline 负责唯一一套逻辑拓扑，底层 graph 不会再重复管理整条链路。

现有 `sv_graph` 的这两个接口没有返回值，部分底层启停错误只能依靠原日志观察；HAL 返回成功不等于所有底层 SDK 操作均已被逐项确认。该方案也仍保留原 graph 构造带来的调试服务依赖。

## 7. 绑定与图像数据流转

### 7.1 HAL 只描述连接

HAL 不要求图像经过 App，也不创建统一的帧搬运循环。绑定完成并启动之后，数据沿底层链路自动流转。

这里的“自动”指业务代码不逐帧参与，不能据此推断图像一定不经过 DDR，或数据“全部在 DMA 内部”。实际存储、硬件通路和同步由平台实现决定。

### 7.2 自动绑定与软件取帧

308G 的 `input_endpoint` 描述接收端支持硬件绑定、软件回调还是两者都支持，以及所需的绑定类型。它属于平台实现信息，不向 HAL 暴露 `REALTIME/FRAME_BASE` 等 SDK 细节。

SCL 绑定下游时优先尝试可用的硬件绑定；需要软件回调时，由 adaptor 内部补入 pull：

```text
HAL 逻辑链路： SCL.output[0] ──→ fb.input[0]

BSP 实际链路： sv_scl.output[0] ──→ nv12_pull ──→ linux_fb
```

HAL 不单独定义 pull 节点，因为取帧桥接属于平台实现方式。`sigma_308_scl::m_pulls` 按输出口编号保存 pull；同一输出口的多个软件消费者共享一个 pull，而不是每连接一个节点就重复取帧。最后一个软件消费者断开后，释放对应 pull。

pull 在连接阶段按需创建；启动时下游已准备好，再启动取帧；停止 SCL 时先等待 pull 线程及在途回调退出，再停止底层 channel，之后 pipeline 才停止下游消费者。

## 8. 内存、拷贝与线程约束

图像 buffer 的容量、生命周期及拷贝次数是设计约束。平台实现应优先复用硬件绑定；确实需要软件处理时，使用有上限的缓冲池和队列，并让异步消费者持有共享使用权，不能只保存裸指针。

当前实现并非全链路零拷贝：

| 路径 | 当前实现 |
| --- | --- |
| VIF → ISP → SCL | 使用底层绑定，App/HAL 不搬运像素 |
| 308G SCL → pull | 将硬件 NV12 的有效 Y、UV 行复制为紧凑数据，去掉 stride/padding；最多复用 15 个 buffer，无空闲项则丢弃新帧 |
| pull → fb 队列 | 使用共享指针持有同一帧，最多排队 3 帧，满队列丢弃新帧 |
| fb 显示线程 | NV12 转 BGR666，复用转换结果容器，再写入显存并翻页 |
| test Sensor / file | Sensor 缓冲池 15 帧；文件队列最多 15 帧，满时丢弃新帧，停止时排空 |

队列容量与池容量不是同一个概念；排队、正在处理以及多个消费者同时持有的帧都会占用池。共享指针解决使用权，仍需要显式限制最大占用量。

控制逻辑在调用线程串行执行。308G pull 使用底层取帧线程，fb 使用独立显示线程；停止必须等待生产及回调结束，再排空消费者队列，最后释放显存、文件或底层节点。

软件测试文件节点写入失败时记录异常信息，不主动停止整条 pipeline；原 `sv_render_file` 也未提供完整的写盘失败反馈。统一的异步故障上报机制尚未实现。

## 9. 通用接口与项目定制

可复用的通用能力应正式定义到 HAL，平台专属控制则通过：

```cpp
custom_process(command, payload, payload_size)
```

HAL 不解释命令及数据内容，协议由 App 与 adaptor 共同约定，可放在独立协议头文件中。该接口是同步调用，返回后实现不得继续访问调用者的 payload；需要异步执行时，必须自行复制参数并定义使用权。

这允许项目在不修改通用 HAL 的情况下增加平台专属功能，但使用这些协议的业务分支仍然依赖对应平台，并非自动具备可移植性。

该入口也**不保证整个 C++ HAL 的二进制兼容性**。修改虚函数、对象布局或公开数据结构仍可能造成应用与动态库不匹配；目前尚无完整的 ABI 版本协商方案。定制协议自身也应约定命令、数据长度、版本及不支持时的返回规则。

## 10. 平台工厂与构建选择

App 只调用 `hal::create_factory()`，具体定义由被选中的 `platform_factory.cpp` 提供。新增平台时实现工厂、节点 adaptor 及必要 backend，再加入构建选择；不需要在 main 中增加芯片判断。

| HAL_PLATFORM | 当前状态 |
| --- | --- |
| `sigma_308` | 308G Sensor、ISP、SCL、文件及 framebuffer 适配 |
| `test` | 软件 Sensor、ISP、SCL、文件适配；尚无 fb 工厂实现 |
| `hisi` | 工厂骨架，节点创建返回空 |

### SEE0115 SDK

在用户准备好的 Docker SDK 环境中，从 `sdk/verify/sample_code` 目录构建：

```sh
make applications/hal_demo2 HAL_PLATFORM=sigma_308
```

外层 `hal_demo2.mk` 选择源码、SDK 宏和链接库，`dep.mk` 选择 `svel/svbs` 依赖，目标程序名为 `prog_hal_demo2`。必须与底层库保持影响对象布局的宏定义一致，例如 `SV_ISP_SSC379G`。

### CMake 软件开发

具备本机构建环境时可选择软件平台：

```sh
./sxl_build.sh test
ctest --test-dir build/test --output-on-failure
```

脚本默认平台为 `test`，构建目录为 `build/<platform>`；CMake 本身的默认平台为 `sigma_308`。当前 CMake 尚未配置完整的 308G SDK 源码和链接依赖，硬件版本以外层 SDK mk 为准。

**编译软件平台不代表当前 camera 能运行。** 当前 main 使用 fb 预览，而 test 工厂尚未实现 `HW_TYPE_LINUX_FB`；需要继续适配或显式接入原有软件文件示例。`run.sh` 仍直接运行 `build/test/hal_demo`，不会自动选择硬件程序。

## 11. 当前 308G 最小预览

`sx_app::camera` 由外部传入工厂，仅依赖 HAL 组织：

```text
sensor ──→ isp ──→ scl ──→ fb
 sv_vif    本地 preview_isp   sv_scl    本地 linux_fb
```

关键配置与职责：

- Sensor：使用 SEE0115 相同设备的 VIF，当前固定模式 4，9:16 的 3K（1728×3072），30fps。
- ISP：使用本地 `bsp_308g::isp_tuning` 和 `bsp_308g::calibrate_service`，按模组选择普通 IQ bin；当前创建参数设置为 `rotate_180`，让所有下游使用统一方向。
- SCL：realtime0，当前工厂固定输出口 0 为 170×304 NV12；虽然对象声明三个输出口，本版仅实现输出口 0 的使用。
- fb：独立节点，打开 `/dev/fb0`，转换为面板需要的 BGR666 三字节存储，居中写入显存；几何条件需要时仍有 90° 坐标映射。未在 fb 中添加屏幕倒装的 180° 补偿。
- main：持续预览，`sigaction` 监听 SIGINT（Ctrl+C）和 SIGTERM；handler 只设置 `exit_requested`，主线程再执行 `camera.stop/deinit`。信号不强制取消底层正在进行的阻塞调用。

Sensor、ISP、SCL 先依次初始化并连接，再接入 fb，确保下游可查询已建立的上游信息。camera 初始化失败时也执行清理，并保留清理失败的 pipeline 供重试。

fb 的定位是显示输出。目前为接入实际面板，BSP 内仍包含 NV12 到显示格式的转换与坐标映射；通用图像算法和方向统一不应继续堆积到该节点中。当前无 SEE0115 UI 叠加、业务 IPC 或动态转屏功能。

## 12. 阶段演进与验证状态

| 阶段 | 设计选择及原因 | 验证状态 |
| --- | --- | --- |
| 软件链路 | 用独立 test BSP 验证节点、绑定、池和队列，不依赖芯片 | 保留源码和测试；本文整理时未重新运行 |
| 308G 文件链路 | 复用 VIF、ISP、SCL、sv_render_file，adaptor 隐藏 pull | 用户已上板确认文件链路生效 |
| 308G fb 链路 | 新增独立 fb 节点替代文件，camera 不搬运图像 | 用户已上板确认屏幕正常出图 |
| 图像方向 | 用户发现相对正式项目倒立；正式项目存在屏幕方向补偿，决定改在 ISP 统一旋转，所有下游同步 | 已写入 180° 参数，尚未收到该修改的上板反馈 |
| 信号退出 | 从固定运行 3 秒改为等待 Ctrl+C / SIGTERM，再正常清理 | 已完成静态检查与两轮审查，尚未收到运行反馈 |

基础显示通过不代表 ISP 旋转、反复启停、多消费者或异常路径都已验证。当前也不提供完整的能力协商、在线重配、共享硬件资源调度和动态支路管理。

## 13. 容易疏漏的点

- 不要让 HAL 或 App 包含 MI SDK、`sv_element` 或具体 adaptor 头文件。
- HAL 的边不一定等于一条 BSP 边；软件连接可能包含隐含 pull，拆链及清理必须一起覆盖。
- 同一 SCL 输出口共享 pull，不能按下游节点各建一个，也不能在仍有消费者时释放。
- `shared_ptr` 不等于无限内存；缓冲池、队列必须保留上限与满时策略。
- 像素格式同为 YUV420 也不代表布局相同。I420、NV12、有效宽度、stride、padding 必须分清。
- 节点先初始化再登记；`pipeline.deinit()` 不负责替节点反初始化。
- 下游先启动，上游先停止；先等待线程及回调退出，再拆链释放资源。
- 不要对原 BSP `get_instance()` 已启动的 channel 重复启动；SCL 的 `m_channel_started` 与 HAL 的 `m_running` 分别记录这两层状态。
- 不要把原 sv_graph 再当成完整图管理器使用，避免两套拓扑重复启停。
- 不要把工厂占位、接口存在或静态审查通过写成硬件能力已验证。

## 14. 快速接手指南

建议按下面顺序阅读：

1. `app/main.cpp`、`app/camera/camera.cpp`：工厂、预览组装、退出与清理入口。
2. `hal/hal_pipeline.h/.cpp`：拓扑、启停、回滚及 `clear_nodes()`。
3. `hal/hal_base_node.h`、`hal/hal_node_port.h`、`hal/hal_media_info.h`：接口边界与端口查询。
4. `hal_adaptor/sigma/sigma_308_factory.cpp`、`sigma_308_pipeline_backend.cpp`、`sigma_308_element_control.cpp`：平台对象如何接入。
5. `sigma_308_scl.cpp` 的 `connect_next/disconnect_next/start_pulls/stop_pulls`：隐含 pull 的共享和生命周期。
6. `bsp/308g/nv12_pull.cpp`、`linux_fb.cpp`：真实 buffer 布局、池、队列和显示线程。

下一轮验证先确认 ISP 180° 后的画面方向、持续预览及 Ctrl+C 正常退出，再检查初始化期间退出、启动失败清理、反复运行及软件分支共享。日志可从 `Camera:`、`308G ISP:`、`308G SCL:`、`308G pull:`、`308G fb:` 前缀定位；本最小应用没有另行定义业务 IPC 协议。

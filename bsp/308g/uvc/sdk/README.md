# sv_hal 本地 UVC SDK 副本

来源及原始 SHA256 见 SOURCE.json。版权声明保留在各源文件中；不修改或链接公共 ss_uvc，也不依赖 sv_stream_demo 应用源码。

本地改动：

- MJPEG/H264 五档均限定30fps，与 resources/sv_hal_uvc_configfs.sh 顺序一致。
- App 启动回调完成后才启动 USB；传播失败，DISCONNECT 主动停流并通知 App。
- 按实际 REQBUFS 数量管理 MMAP 缓冲；保存部分映射，失败保留可重试清理；校验 DQBUF 索引和 S_FMT/G_FMT 实际格式。
- 记录事件/视频线程创建结果，仅 join 创建成功的线程。
- 标准曝光和固定64字节SVC1云台XU经本地有界回调交给App；SETUP只验长度，DATA完整到达后才执行。其他控制及STILL拒绝，样例固件/MTD/内存命令仍不启用。
- Probe/Commit 检查长度，GET_LEN 返回两字节；typeof 改为 __typeof__，兼容项目 C11。

当前只支持单路 MMAP/isoc；不把 SDK 中遗留的其他模式视作已验证能力。业务控制与XU只通过App接入，不能恢复样例的ISP/内存/固件命令代替业务设计。

尚未编译或上板。核对原SDK时应比较指定文件与其原始SHA，不根据文件名相同推断二进制兼容。

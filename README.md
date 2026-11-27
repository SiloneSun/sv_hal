# sv_hal

基础抽象和主机 test demo 使用原 CMake 入口。SEE0115 硬件预览使用独立 SDK 入口：

```sh
# 在既有 SEE0115 Docker/SDK 编译环境的 sample_code 目录执行
make MODULES=applications/hal_demo HAL_PLATFORM=sigma_308g
```

产物：`out/<arch>/app/prog_hal_demo`。先停止原相机业务，再在板端运行；SIGTERM/SIGUSR1 通知主线程停止、解绑和释放。

真实链路：`hal_sensor -> hal_isp -> hal_scl -> hal_linux_fb`。APP 不包含平台头文件，308G BSP 复用相邻 SDK 的 sv_element 和校准服务。

当前未编译、未上板验证。详细修改、硬件参数及验证步骤见 [本次更新说明](doc/2026-11-26-172323-接入基础硬件预览链路.md)。

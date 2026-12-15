# spdlog 本地依赖

- 上游：https://github.com/gabime/spdlog
- 版本：v1.12.0
- 来源：https://codeload.github.com/gabime/spdlog/tar.gz/refs/tags/v1.12.0
- 来源归档 SHA-256：`4dccf2d10f410c1e2feaff89966bfc49a1abb29ef6f08246335b110e001e09a9`
- 本目录保留上游完整 `include/` 和 `LICENSE`，文件内容未经修改。
- 内置 fmt 的许可证位于 `include/spdlog/fmt/bundled/fmt.license.rst`。

后续日志模块使用本目录的头文件，不依赖公共库目录中的 spdlog 副本。
本地依赖已接入 `utils/logging.cpp` 的独立模块构建；sv_hal 本地日志已迁移，
应用通过 main 初始化和关闭日志，原 sv_element/SDK 内部日志不在迁移范围。
spdlog/fmt 只在该实现文件中使用，按头文件模式构建，不使用全局注册表或全局
线程池；SDK include 路径优先选择本目录，避免混入公共库目录中的不同头文件。
后续升级须核对与同进程其他依赖的版本、编译选项及符号兼容性。

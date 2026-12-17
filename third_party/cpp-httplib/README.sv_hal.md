# cpp-httplib 本地依赖

- 上游：https://github.com/yhirose/cpp-httplib
- 版本：v0.18.3
- 来源：https://codeload.github.com/yhirose/cpp-httplib/tar.gz/refs/tags/v0.18.3
- 来源归档 SHA-256：`a0567bcd6c3fe5cef1b329b96245119047f876b49e06cc129a36a7a8dffe173e`
- 保留上游 httplib.h 和 MIT LICENSE，源码未经修改。
- 仅可选 app/web 模块使用；不启用 OpenSSL、zlib、Brotli 等额外依赖。
- 关闭 SV_HAL_ENABLE_WEB 后不编译该模块，也不加入该依赖的 include 路径。

# DLP4500Ctrl

独立的 DLP LightCrafter 4500 / DLPC350 控制模块。它通过 HIDAPI 与控制器通信，target 为 dlp4500_core，CMake alias 为 DLP4500::Core。该模块与当前 DLP3010 采集链路分开使用，设备型号和协议不可互换。

## 默认控制接口

include/dlp_sdk.hpp 在默认 control-only 配置中提供 dlp4500 命名空间 API，包括连接/关闭、Flash 图案 LUT 配置、准备和启停图案序列、RGB LED PWM、触发输出配置及状态读取。接口约束和触发时序细节以头文件注释为准；操作前应停止正在运行的序列，并按 PreparePatternProjection 的前置条件调用。

默认 DLP4500_CONTROL_ONLY 模式不启用旧版 OpenCV 图像/图案 SDK。要构建旧版 SDK 类，可显式设置 DLP4500_BUILD_LEGACY_SDK=ON，并提供匹配的 OpenCV 开发包。

## 构建

CMake 3.16 或更新版本、C++11 和 Threads 是基础依赖。默认启用 bundled HIDAPI，源代码须在 third_party/hidapi-master；也可以关闭 DLP4500_USE_BUNDLED_HIDAPI 并提供系统 HIDAPI 头文件和库。

~~~powershell
cmake -S drivers/DLP4500Ctrl -B drivers/DLP4500Ctrl/build -DDLP4500_BUILD_SAMPLE=OFF
cmake --build drivers/DLP4500Ctrl/build --config Release
~~~

交互式控制样例由 DLP4500_BUILD_SAMPLE 控制。当前扫描程序采用 DLP3010Ctrl；除非应用明确链接并配置本模块，否则单独构建成功不表示 DLP4500 已接入 GUI 或旋转扫描流程。

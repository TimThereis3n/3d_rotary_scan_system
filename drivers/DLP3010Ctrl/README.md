# DLP3010Ctrl

DLP3010Ctrl 封装 TI DLPC34xx 命令接口和 Cypress USB-I2C 通信，向应用提供图案序列播放、相机触发同步、LED 电流设置及只读诊断。CMake library target 名为 dlp_core。

## 主要接口

高层接口位于 include/dlp_control.h，实现在 src/dlp_control.cpp。常用操作包括：

- InitConnectionAndCommandLayer：初始化通信并连接控制器。
- PreparePatternProjection / StartPatternSequence：先准备内部图案模式，再启动序列。
- PlayOnce / PlayContinually / StopProjection：单次播放、循环播放和停止。
- EnableTriggerOut2 / DisableTriggerOut2：配置相机曝光同步输出。
- SetLedCurrentMilliAmps、ApplyLedCurrentMilliAmps：设置 RGB LED 目标电流。
- DiagnoseDlpReads、ReadLedCurrent：只读状态和电流诊断。

C API 返回值和资源生命周期以头文件声明为准。多个程序不要同时占用控制器的 USB-I2C 接口。

## 构建与依赖

工程使用 CMake 3.10 或更新版本，C99/C++11。Windows 构建依赖匹配架构的 Cypress USB-Serial SDK（头文件、导入库和运行时 DLL）；扫描程序还依赖 Basler Pylon 和 OpenCV。Linux 分支使用 libusb-1.0，但本仓库的相机与扫描应用仍按各自文档所列的平台依赖构建。

~~~powershell
cmake -S drivers/DLP3010Ctrl -B drivers/DLP3010Ctrl/build -DBUILD_SAMPLE=OFF
cmake --build drivers/DLP3010Ctrl/build --config Release
~~~

需要交互式控制台示例时将 BUILD_SAMPLE 设为 ON。驱动运行库位于本地依赖目录并由 .gitignore 排除；如果配置或链接报告缺少 Cypress 文件，请先检查 SDK 安装和架构匹配，不要替换或上传第三方二进制文件。

## 源码与 SDK 边界

仓库维护 `src/cypress_i2c.c`、`include/cypress_i2c.h` 和 `src/cypress_timer_win.c` 的
项目适配，保留原许可证注释。Cypress 的 `CyUSBSerial.h`、导入库/DLL、官方 Linux
SDK 仍需从已有合法 SDK 安装准备，不随此源码同步。
TI 生成 API 的 `src/dlpc_common.c`、`src/dlpc34xx.c` 与 `include/dlpc_common.h`、
`dlpc_common_private.h`、`dlpc34xx.h` 按原本地 SDK 布局准备，未复制完整 SDK 入库。
首次检出需补齐这些外部文件后再构建驱动和 GUI；独立重建核心不需要这些硬件 SDK。

Linux 另需可链接的 ARM64 `libcyusbserial.so`，通过 `CYUSB_SERIAL_LIBRARY` 指定；
现有脚本从官方 Linux SDK 源码交叉构建并 staged。适配器处理 Linux
`CyLibraryInit`/`CyLibraryExit` 生命周期；Windows 保留该 SDK DLL 的 BOOL/结构体 ABI
适配。无设备的生命周期桩测试在 `3Drr-linux-arm64/tests/host/cypress_i2c_lifecycle_test.c`。

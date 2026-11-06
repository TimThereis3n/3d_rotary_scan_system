# Windows 平台入口

平台为 Windows x64，C++ 使用现有 MSVC/Visual Studio、Qt、PCL、OpenCV、HDF5
及相机/投影仪 SDK 配置。共享源码仍在根目录 `applications/`、`drivers/`、`cmake/`。
本目录不复制算法、不移动 SDK，也不改变已有 CMake 缓存和可执行程序路径。

2026-11-06：Windows GUI已切换到**16像素周期、16帧T16**，默认新实测棋盘标定及配套连续映射。普通merged为默认结果，visibility筛选为参数页可选项，默认关闭；GUI运行不调用MATLAB。Jetson现也已同步相同T16功能，见[Jetson同步报告](../applications/reconstruction_cpp/reports/JETSON_T16_SYNC_20261106.md)。详见[集成与验证报告](../applications/reconstruction_cpp/reports/WINDOWS_T16_GUI_INTEGRATION_20261106.md)。

从仓库根目录，在 PowerShell 中执行：

```powershell
# 只检查已有构建目录，不构建、不启动程序。
./Windows/build.ps1 -CheckOnly
# 编译全部软件模块；单进程沿用现有配置，避免并行 MSBuild 的已知问题。
./Windows/build.ps1
./Windows/build.ps1 -Component Reconstruction -RunTests
./Windows/build.ps1 -Component GUI -RunTests
./Windows/build.ps1 -Component Scanners -RunTests
```

首次检出没有 CMakeCache 时，先按各模块 README 配置依赖，再使用入口脚本。
入口不自动替换编译器、生成器、库版本或 SDK，也不会从 ARM64 目录取库。
扫描程序的测试只使用 CTest 已注册的离线检查；不直接调用采集可执行程序。

| 内容 | 位置 |
| --- | --- |
| GUI 源码及使用说明 | [applications/reconstruction_gui](../applications/reconstruction_gui/README.md) |
| 重建及 MATLAB 对照 | [applications/reconstruction_cpp](../applications/reconstruction_cpp/README.md) |
| 旋转采集/online_scan | [applications/rotary_scan](../applications/rotary_scan/README.md) |
| Windows T16单组采集 | `applications/PST16_CyclicGC/cpp/`；由GUI传入16帧及group_1命名参数 |
| 依赖与部署 | [drivers](../drivers/README.md)、[cmake](../cmake/README.md) |

构建后的 GUI 通常为 `applications/reconstruction_gui/build/Release/reconstruction_gui.exe`；
其他生成器可能直接放在 `build/`。通过 GUI 或扫描入口启动硬件任务会进行真实采集/运动。
本入口只构建和运行已注册测试，不启动硬件扫描。

厂商 SDK 安装包、受许可约束的头文件/库、标定 MAT、原图、点云和编译产物需在本地准备，
不随源码发布。相机 YAML 和 SDK 的本地目录说明见各模块 README。
其中 DLP3010 的 TI 生成 C API（`dlpc_common.c`、`dlpc34xx.c` 及配套头文件）和
Cypress 的 `CyUSBSerial.h` 仍按本地 SDK 布局准备；仓库发布的是项目维护的
`cypress_i2c.c/.h` 适配器及 Windows 计时包装，不上传完整厂商 SDK。

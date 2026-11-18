# 结构光三维重建与旋转扫描系统

本仓库包含结构光图像采集、相位到深度标定、点云重建、旋转台多视角配准和 Qt 桌面 GUI，支持 Windows x64 与 Jetson Linux aarch64。当前主线采集与重建均由 C++ 实现；MATLAB 脚本是最初的算法验证与标定跳板，现仅作算法参考和性能对照，不作为生产流程。

## 两个平台入口，共享核心源码

| 平台 | 入口与说明 |
| --- | --- |
| Windows x64 | [Windows/](Windows/README.md)，`Windows/build.ps1` |
| Linux aarch64 / Jetson | [Linux-aarch64/](Linux-aarch64/README.md)，`Linux-aarch64/run.sh` |

`applications/`、`drivers/`、`cmake/` 为两端共用源码。底层交叉工具链继续保留在
`3Drr-linux-arm64/`，兼容既有 CMake 缓存、SDK 和构建路径；不把算法复制到两份目录。
学习资料：[交叉编译学习笔记](交叉编译学习笔记.md)、
[对称物体配准与眼部异常诊断](applications/reconstruction_cpp/SCAN_QUALITY.md)。

## 模块导航

| 模块 | 说明 |
| --- | --- |
| [应用目录导航](applications/README.md) | 应用模块、数据流和入口索引 |
| [静态采集](applications/static_scan/README.md) | 单组结构光图像采集程序 |
| [旋转采集与在线扫描](applications/rotary_scan/README.md) | 24 视角采集及边采集、边重建、增量配准 |
| [C++ 重建](applications/reconstruction_cpp/README.md) | 深度生成、点云处理、旋转配准与融合 |
| [重建 GUI](applications/reconstruction_gui/README.md) | Qt 硬件控制、参数设置、任务状态和点云预览 |
| [手机扫描伴侣](applications/mobile_companion/README.md) | Android 点云/网格查看、离线模型库和独立 HTTPS 结果发布服务 |
| [MATLAB 重建](applications/reconstruction_matlab/README.md) | 标定、解相位、重建和 ICP 的参考实现与性能对照（非主线） |
| [采集数据目录](applications/image_saved/README.md) | 本地标定图和扫描数据布局 |
| [驱动目录导航](drivers/README.md) | 相机、投影仪和平台控制模块 |
| [CMake 辅助脚本](cmake/README.md) | 运行时 DLL 部署规则 |

## 推荐工作流

1. 按采集数据目录说明准备标定集和扫描组。
2. 完成相机参数及相位—深度映射标定；标定脚本可用 MATLAB 流程（参考与对照用途），实际重建以 C++ 后端为准，见 [applications/reconstruction_cpp](applications/reconstruction_cpp/README.md)。
3. 使用静态采集程序验证单组图案、相机触发和图像命名，再按旋转扫描说明运行多视角流程。
4. 离线重建、逐组配准与融合使用 C++ 重建模块；GUI 操作见 GUI 说明。

采集命令会连接硬件并驱动投影仪或旋转平台。先查看对应模块的参数说明；帮助选项与旋转程序的 dry-run 不执行真实采集。真实硬件测试需要相机、投影仪、控制器、串口和安全的机械空间。

## 数据与坐标

当前主线结构光方案为 T16 五位半周期编码，单组包含 16 张图：黑场与白场 2 张、5 位 Gray 正码 5 张、5 位反码 5 张、4 张相移图。旧 T40 方案为四位全周期编码、6 位 Gray、单组 18 张，仅用于回放历史数据，不能与 T16 混用。C++ 重建输出坐标和深度以毫米计；采集事件日志记录软件命令和图像状态，不代表旋转台具备绝对位置反馈。旋转轴为开环控制，配准结果应结合日志、点云和验收指标检查。

相机原图、MATLAB 标定文件、扫描结果和编译目录属于本地数据或构建产物，不作为源码提交。请按各模块说明准备输入数据。

## 构建

仓库中各应用依赖不同的工具链与厂商 SDK，按对应模块说明单独配置和构建。主要组件包括 CMake、Visual Studio/MSVC x64、Qt、PCL、OpenCV、HDF5、Basler Pylon、Cypress USB-Serial，以及可选的 MATLAB。不要假设顶层 CMake 一次配置即可构建全部应用。

现有结构光图案记录为 40 像素周期、4 步相移；原有开发记录将 16 像素周期、6 步相移列为后续精度优化方向，该计划不表示当前程序已采用新图案。

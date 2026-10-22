# 硬件驱动模块

本目录封装相机、DLP 投影仪、连续旋转云台和位移台的底层接口。应用通过各模块导出的 CMake library target 链接驱动；具体 SDK 和运行时文件依赖平台及本地设备。

| 模块 | 设备/接口 | 主要说明 |
| --- | --- | --- |
| CAMERACtrl | Basler Pylon 相机、OpenCV 图像处理 | [README](CAMERACtrl/README.md) |
| DLP3010Ctrl | DLP3010 / DLPC34xx 投影控制 | [README](DLP3010Ctrl/README.md) |
| DLP4500Ctrl | DLP LightCrafter 4500 / DLPC350 HID 控制 | [README](DLP4500Ctrl/README.md) |
| PLATFORMCtrl | 360°连续旋转 PAN 与摆臂 TILT | [README](PLATFORMCtrl/README.md) |
| DHPositionPlatformCtrl | 大恒 GCD040101M 位移台串口控制 | [README](DHPositionPlatformCtrl/README.md) |

当前扫描程序使用 DLP3010、相机和旋转平台驱动；DLP4500 是独立的控制模块，不能与 DLP3010 的命令和图案配置混用。每个 CMake 工程单独构建时可关闭不需要的 Sample 目标，具体参数见对应 CMakeLists.txt。

相机、投影仪和平台 API 会连接或改变真实设备状态。未接设备时只做源代码/构建检查；硬件动作必须在确认连接、触发线和机械安全后执行。厂商 SDK、DLL、固件、实验数据和凭据不应作为项目源码提交。

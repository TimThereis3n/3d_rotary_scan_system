# Linux aarch64 平台入口

面向 Jetson Orin NX 的 Linux ARM64。标准架构名称为 **aarch64**，不是 x86-64。
共享业务源码在根目录 `applications/` 和 `drivers/`，不复制一份 Windows 算法。

2026-11-12 后续：T16 相移/Gray 解码与连续深度映射 CUDA 已完成并部署，GUI 默认 `auto` 实测使用 GPU，旧 T40 CUDA 保留。五组旧图逐文件/位姿一致，GUI 参数三组回放中位耗时缩短20.67651%；详见 [T16 CUDA 报告](../applications/reconstruction_cpp/reports/T16_CUDA_20261112.md)。

2026-11-12：最新测量/拟合/编辑、自动清理、T16 CPU 并行及 ICP 停止修复已部署 Jetson，旧图逐文件与位姿回归通过；独立手机发布服务已部署，K70 用户确认下载和旋转查看点云。清理测试现纳入部署检查。此同步基线保留旧 T40 CUDA，T16 CUDA 另行开发；详见[同步报告](../applications/reconstruction_cpp/reports/JETSON_SYNC_20261112.md)。

2026-11-06：Jetson GUI现已同步Windows的16像素周期、16帧T16流程，使用新实测标定及配套连续映射，普通merged默认、visibility可选且默认关闭。T16当前使用CPU，既有T40 CUDA路径仍保留。板端5组与Windows深度/XYZ完全一致，4组在线回放与融合验证通过，详见[Jetson T16同步报告](../applications/reconstruction_cpp/reports/JETSON_T16_SYNC_20261106.md)。

从仓库根目录，在 WSL Ubuntu 22.04 中执行：

```bash
bash Linux-aarch64/run.sh --help
bash Linux-aarch64/run.sh --check build-reconstruction
# 初次准备依赖；下面的 jetson 是已配置的 SSH 别名。
bash Linux-aarch64/run.sh sync-sysroot jetson
bash Linux-aarch64/run.sh sync-reconstruction jetson
bash Linux-aarch64/run.sh build-cypress
bash Linux-aarch64/run.sh build-reconstruction
bash Linux-aarch64/run.sh build-gui
bash Linux-aarch64/run.sh build-scanners
# 仅在确实需要更新板端验证包时执行：
bash Linux-aarch64/run.sh deploy-gui
# 已有可用运行包，仅更新 GUI，保留板端原生 CUDA 后端和私有运行库：
bash Linux-aarch64/run.sh deploy-gui --gui-only
bash Linux-aarch64/run.sh verify-gui
```

`--check` 只检查入口和打印脚本位置；其后的参数不执行。其他命令委托现有脚本，保留
参数边界和退出码，不自动连接相机、投影或发送运动命令。`verify-cypress` 会执行 USB
库初始化/枚举；部署和验证会写 SSH 用户的专用验证目录，具体范围见对应脚本。

底层工具链、Qt/udev 部署模板和脚本继续在
[3Drr-linux-arm64](../3Drr-linux-arm64/README.md) 中维护。
这是一层有意保留的兼容实现：已有 CMakeCache 记录了该工具链/CMake 工程的绝对位置，
本地 SDK 也放在旧目录；直接搬动会令现有缓存失效。新入口统一为本目录，现有 SDK、
sysroot、staging、构建输出及板端目录不移动。

| 路径 | 用途 |
| --- | --- |
| `$HOME/3drr-arm64/sysroot` | 从 Jetson 同步的 ARM64 头文件和库 |
| `$HOME/3drr-arm64/stage/qt65-arm64` | Qt 6.5.3 目标库；另需同版本主机工具 |
| `$HOME/3drr-arm64/stage/cypress` | 重新交叉编译的 Cypress 库 |
| `$HOME/3drr-arm64/build` | 重建、GUI 和扫描的交叉编译输出 |
| `~/3drr-arm64-validation/gui`（板端） | GUI 和四个任务后端的既有验证部署 |

可用 `THREEDRR_WORK_ROOT`、`THREEDRR_SYSROOT`、`THREEDRR_JOBS` 调整已支持的构建配置。
首次 GUI 配置可设置 `THREEDRR_QT_HOST_ROOT` 指向同版本 x86-64 Qt 主机安装。
部署脚本读取 `THREEDRR_JETSON_TARGET`，同步/部分验证脚本还接受目标作为第一个参数；
首次操作前先核对 SSH 别名的实际 HostName。SDK、标定和数据需在本地准备。

**CUDA 特别说明：**现有交叉编译脚本构建的是 CPU 兼容版本。2026-10-27 的 CUDA 加速
后端使用 Jetson 本机 CUDA 12.6 原生构建，详见
[CUDA 构建说明](../applications/reconstruction_cpp/CUDA_ACCELERATION.md)。普通
`deploy-gui` 会部署 WSL 构建的重建后端，可能覆盖板端 CUDA 版本。使用 `deploy-gui --gui-only` 可以仅同步 GUI、GUI 测试及图标，保留既有任务后端、
Qt/Pylon/Cypress 私有运行库和启动脚本；首次部署仍使用完整方式。完整部署前确认需要，
更新后检查 `reconstruction_timings.csv` 的 `backend` 列。

完整原理、实际命令、排错和验证边界见根目录
[交叉编译学习笔记](../交叉编译学习笔记.md)。

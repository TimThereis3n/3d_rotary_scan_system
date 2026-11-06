# Jetson ARM64 交叉编译起步

新的 Linux 平台入口见 [Linux-aarch64](../Linux-aarch64/README.md)，完整原理见
[交叉编译学习笔记](../交叉编译学习笔记.md)。本目录保留底层脚本、工具链及本地 SDK
路径以兼容已有缓存。以下 2026-10-25 记录为当时状态；后续完整扫描与 CUDA 验证以
[PROJECT_PROGRESS.md](../PROJECT_PROGRESS.md) 最新条目为准。

此目录保存 WSL2 → Jetson 的工具链、依赖同步和板端验证脚本。源码仍使用仓库现有 applications/reconstruction_cpp；不复制或替换 Windows 可执行程序。

2026-11-06已完成T16与Windows功能同步，构建/部署脚本纳入16帧capture_once，GUI和Linux在线入口使用新标定。新T16使用CPU，板端原生构建保留旧T40 CUDA；新版已部署到既有GUI目录。实际验证、备份和跨平台误差见[同步报告](../applications/reconstruction_cpp/reports/JETSON_T16_SYNC_20261106.md)，下方旧日期记录作为历史保留。

## 已验证环境与范围

2026-10-25 实际执行：

| 项目 | 版本/结果 |
| --- | --- |
| WSL2 构建机 | Ubuntu 22.04，aarch64-linux-gnu-g++ 11.4，CMake 3.22，Ninja |
| Jetson | aarch64，Ubuntu 22.04，glibc 2.35 |
| JetPack / L4T | 6.2.1+b38 / 36.4.7 |
| 目标库 | OpenCV 4.8.0、PCL 1.12.1、Eigen 3.4、HDF5 1.10.7、libusb 1.0.25 |
| Qt 6.5.3 | Core、Widgets、SerialPort、Core5Compat、OpenGL、OpenGLWidgets、Concurrent 的 ARM64 库已 staged 并核验 ELF 架构 |
| Basler Pylon | Jetson SDK 12.2.0.1265；CMake 包、头文件和所需 ARM64 库已同步到本地 sysroot（约 36 MB） |
| Cypress | 官方 Linux SDK 源码交叉构建成功，ELF AArch64，12 个需要的 Cy* 符号存在 |
| Cypress 板端自检 | 初始化、USB 枚举、退出均成功；BOOL=1、I2C 配置结构 ABI 检查通过 |
| 命令行重建 | 启用 PCL 的 Release 交叉构建成功，板端动态库均能解析 |
| 板端现有自检 | pipeline-self-test、registration-self-test、scan-self-test 全部通过 |
| GUI / 扫描程序 | GUI、6 个测试目标、CAMERACtrl、static_scan、rotary_scan、online_scan 均交叉编译为 AArch64；GUI 及测试已部署到 Jetson，动态依赖全部解析，6 个板端测试通过 |

这些是基础库与合成数据验证；尚未验证真实标定数据重建、DLP I²C 通信、相机采集、转台动作或完整扫描联动。USB 枚举总数包含其他 USB 设备，不代表发现投影仪。

## 目录职责

- cmake/toolchains/jetson-aarch64.cmake：Linux/AArch64 编译器、sysroot 和依赖搜索隔离；可用 THREEDRR_EXTRA_FIND_ROOTS 增加目标库 staging 前缀。
- cmake/cypress/CMakeLists.txt：独立包装官方 SDK 源码，生成共享库和自检程序。
- scripts/sync-sysroot.sh：只读获取 Jetson 头文件、C/C++ 运行库和 libusb 开发文件。
- scripts/sync-reconstruction.sh：追加 OpenCV、PCL、HDF5、Boost、OpenNI 和 Pylon 构建依赖，跳过 TensorRT/cuDNN 等大型无关库。
- scripts/relocate-sysroot.py：只调整本地 sysroot 内的绝对符号链接。
- scripts/build-cypress.sh / verify-cypress.sh：构建并部署 Cypress 自检。
- scripts/build-reconstruction.sh / verify-reconstruction.sh：构建重建程序，并在板端运行现有三项自检。
- scripts/build-gui.sh：交叉构建 Qt GUI 和其全部测试目标，并核验 AArch64 ELF。
- scripts/build-scanners.sh：交叉构建静态扫描、旋转扫描和 Linux 在线扫描入口。
- scripts/deploy-gui.sh / verify-gui.sh：部署 GUI、Qt 运行库和无硬件测试到 Jetson 用户目录，并检查动态依赖及运行测试。
- deploy/gui/qt.conf / run-gui.sh：Qt 相对路径配置和 GUI 启动包装器；包装器设置应用目录下的 Qt/Cypress 库与平台插件路径。
- tests/target/cypress_smoke.c：初始化、枚举、释放，不打开设备，不写 GPIO/I²C。
- drivers/：本地厂商 SDK，按供应商许可自行放入，不进入 Git。
- applications/、dependencies/、sysroot/、build/、docs/hardware/：预留本地移植资料位置；当前脚本实际构建目录见下文。

## 前置条件

Windows 安装 WSL2 Ubuntu 22.04。交叉编译工具安装在 WSL，ARM64 开发库和设备 SDK 安装在 Jetson。WSL 不需要安装目标板 CUDA/TensorRT 来构建当前 CPU 重建路径。

WSL 所需工具（未安装时执行）：

~~~bash
sudo apt update
sudo apt install build-essential gcc-aarch64-linux-gnu g++-aarch64-linux-gnu \
    cmake ninja-build pkg-config rsync openssh-client python3
~~~

Jetson 需有 rsync、可用 SSH，以及上述版本的开发头文件和库。不要覆盖板上已有的 NVIDIA OpenCV；脚本同步板端实际依赖，不自动升级软件包。

先在 WSL 的 ~/.ssh/config 配置别名 jetson，指定实际 IP、用户名和已授权密钥。用以下命令确认免密连接和目标架构；不要把密码或密钥写入项目：

~~~bash
ssh -o BatchMode=yes jetson uname -m
~~~

IP 变化时修改该别名的 HostName，脚本不用改。不需要修改 Jetson 网络设置。

将官方 Infineon/Cypress SDK 解压到：

~~~text
3Drr-linux-arm64/drivers/DLP3010Ctrl/CyUSBSerial_SDK_Linux/
  common/header/CyUSBSerial.h
  linux/library/{cyusb,cyuart,cyi2c,cyspi,cyphdc,cyjtag,cymisc}.c
  license/license.txt
~~~

官方包内预编译 x86-64 库不能在 ARM64 使用。本流程直接重新编译 C 源码；GitHub 另一份副本不参与此构建，不修改厂商源码。

## 执行顺序

以下全部在 WSL 执行，从仓库根目录开始：

~~~bash
# 先 cd 到实际仓库根目录
arm64_scripts="$PWD/3Drr-linux-arm64/scripts"

bash "$arm64_scripts/sync-sysroot.sh" jetson
bash "$arm64_scripts/build-cypress.sh"
bash "$arm64_scripts/verify-cypress.sh" jetson

bash "$arm64_scripts/sync-reconstruction.sh" jetson
bash "$arm64_scripts/build-reconstruction.sh"
bash "$arm64_scripts/verify-reconstruction.sh" jetson
~~~

默认工作区是 WSL 的 $HOME/3drr-arm64，避免在 Windows 挂载盘编译大量文件：

~~~text
$HOME/3drr-arm64/
  sysroot/               从当前 Jetson 同步的依赖
  source/applications/   当前工作区重建源码快照
  build/cypress/         Cypress 构建
  build/reconstruction/  ICP_reconstruction ARM64 程序
  build/reconstruction_gui/ Qt GUI 和测试目标
  build/static_scan/     静态扫描程序
  build/rotary_scan/     旋转扫描和 online_scan
  stage/cypress/         库、自检程序、头文件和厂商许可
  stage/qt65-arm64/      Qt 6.5.3 ARM64 目标库
  logs/                  ELF、动态依赖、符号和板端测试结果
~~~

可在执行前设置 THREEDRR_WORK_ROOT 改变工作区，THREEDRR_JOBS 改变构建并行度（默认 2）。构建脚本也接受 THREEDRR_SYSROOT 指定已有 sysroot；该 sysroot 必须来自兼容的目标板。交叉构建 Qt 消费者时，将 Qt staging 前缀加入 THREEDRR_EXTRA_FIND_ROOTS，例如 `$HOME/3drr-arm64/stage/qt65-arm64`。

验证部署只写 Jetson SSH 用户的 ~/3drr-arm64-validation/{cypress,reconstruction}/，不安装系统库、不执行 sudo、不改 udev 或网络配置。重复执行会更新该专用目录中的同名程序与测试输出。

重建脚本复制当前工作区源码（包括已有未提交修改），不自动提交这些源文件。使用 GCC -ffile-prefix-map 避免 __FILE__ 保留 WSL 的绝对路径；板端运行时默认数据路径基于当前目录，实际重建应显式传入 --input、--calibration、--camera、--output。

不要在 x86 WSL 直接运行 ARM64 二进制。三项测试在目标板执行，分别覆盖队列/取消、合成配准/位姿图/光学质量、扫描恢复；不替代真实数据回归。

## GUI 与完整硬件移植的下一阶段

1. Qt 6.5.3 目标库已在 WSL staging；GUI、相机驱动、static_scan、rotary_scan、online_scan 和 GUI 测试目标均已交叉编译并核验为 AArch64。
2. Jetson Pylon 的 Linux 包使用 Universal 相机 API；新增兼容层保留 Windows 的 USB 专用 API，并让 Linux 代码使用 Universal API。相机发现与参数读写目前只通过交叉编译验证。
3. sysroot 同步脚本现在只取 GUI 链接所需的 Pylon 头文件、CMake 文件和 ARM64 库，不复制完整 2.1 GB SDK；同时同步 PCL I/O 的 OpenNI 依赖。
4. GUI、Qt 运行库、xcb/offscreen 平台插件及 Cypress 库已部署到 `~/3drr-arm64-validation/gui/`。板端 `ldd` 无缺失依赖，6 个 Qt/C++ 测试在 offscreen 模式通过；GUI 主窗口尚未在图形登录会话中启动。
5. 图形会话启动验证、Basler 相机采集、投影仪 I²C、转台动作、实时配准显示和性能仍需实机测试；本轮没有访问这些硬件。

构建命令：

~~~bash
bash "$arm64_scripts/sync-reconstruction.sh" jetson
bash "$arm64_scripts/build-gui.sh"
bash "$arm64_scripts/build-scanners.sh"
bash "$arm64_scripts/deploy-gui.sh"
bash "$arm64_scripts/verify-gui.sh"
~~~

GUI 已部署后，在 Jetson 图形登录会话中运行 `~/3drr-arm64-validation/gui/run-gui.sh`。不要在 x86 WSL 运行这些 AArch64 测试二进制。SDK、sysroot、编译产物、测试输出和密钥均不进入 Git。

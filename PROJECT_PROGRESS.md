# 项目进度与交接记录

更新日期：2026-10-26

项目：结构光三维重建与旋转扫描系统

## 当前结论

Windows 侧的采集、重建、配准、融合和 GUI 工作流已有较完整的构建与离线数据验证。WSL2 到 Jetson Orin NX 的 ARM64 交叉编译、部署和无硬件自测也已有成功记录。当前不能视为完整硬件移植验收：Jetson 上投影仪 I²C 连接失败、两个 USB 串口均未收到数据，GUI 主窗口及实时扫描尚未完成整机验证。

实时扫描已有“采集与逐组重建并行、达到条件后增量配准”的实现和 Windows 离线回放记录。实时拼接窗口现已接入 GUI 工作区，但当前改动尚未提交，仍需在 Jetson 图形会话及真实硬件扫描中确认运行效果和性能。

## 已完成的工作

### 扫描、重建与配准

- 项目按相机、DLP 投影仪、旋转平台、静态采集、旋转采集、C++ 重建、MATLAB 对照和 Qt GUI 分模块组织，入口见根目录 [README.md](README.md) 与 [applications/README.md](applications/README.md)。
- C++ 重建支持结构光单组重建、点云处理、多视角配准、失败组回溯及最终融合。已有报告记录真实历史点云与 MATLAB 配准对照、坐标变换检查和配准恢复测试；具体边界见 [REGISTRATION_VALIDATION.md](applications/reconstruction_cpp/reports/REGISTRATION_VALIDATION.md)。
- Windows `online_scan` 入口将采集生产者和重建消费者并行运行；新组逐组重建，第三组后开始增量 ICP，结束时复用已验收位姿进行最终融合。2026-10-22 的离线 24 组回放记录为 24/24 注册成功、回溯恢复 2 组、未解决组 0；另有延迟到达和采集中断测试。细节见 [GUI_BACKEND_INTEGRATION_20261022.md](applications/reconstruction_cpp/reports/GUI_BACKEND_INTEGRATION_20261022.md) 和 [ONLINE_SCAN_VALIDATION.md](applications/reconstruction_cpp/reports/ONLINE_SCAN_VALIDATION.md)。这些是离线图像回放，不等于硬件连续采集验收。

### GUI

- Qt GUI 已接入硬件控制、扫描计划、单组/多组重建、任务状态、参数传递和 PLY 点云预览。预览支持单组及融合点云查看；详细使用与构建说明见 [GUI README](applications/reconstruction_gui/README.md)。
- 2026-10-22 的验证记录中，Windows GUI 及重建后端的命令行测试通过；Jetson 部署记录也包含 GUI、Qt 运行库和测试程序。GUI 自动化测试不覆盖真实设备行为，最近的图形窗口与 OpenGL 验证范围以 [HARDWARE_VALIDATION.md](applications/reconstruction_gui/HARDWARE_VALIDATION.md) 中各次记录为准。
- 相机触发默认关闭，避免相机上电后等待外部触发；对应提交为 `1d799cc`。

### Jetson ARM64 移植

- 目标设备记录为 Jetson Orin NX、Ubuntu 22.04、aarch64、glibc 2.35、JetPack/L4T 6.2.1+b38 / 36.4.7。WSL2 Ubuntu 22.04 用作 x86_64 交叉编译主机。
- `3Drr-linux-arm64/` 已具备 sysroot/依赖同步、Cypress 源码交叉构建、重建、GUI、扫描程序构建、部署及板端验证脚本。Qt 6.5.3 ARM64 运行库和 Pylon 目标库已纳入现有 staging 流程；没有把 Jetson CUDA/TensorRT 纳入当前 CPU 重建链路。脚本和执行顺序见 [ARM64 移植说明](3Drr-linux-arm64/README.md)。
- ARM64 说明记录：Cypress、重建程序、GUI、static_scan、rotary_scan 和 Linux online_scan 已交叉编译；GUI 依赖部署后解析成功，6 个板端无硬件测试通过，重建的 3 项板端自测通过。这些结果来自软件/合成数据验证，不证明真实相机、DLP、串口、旋转台或整机扫描已通过。

## 正在推进的工作

当前工作区的未提交修改集中在 ARM64/Linux 适配与实时拼接预览，主要包括：

- Linux Pylon Universal API 兼容层，以及相机驱动和扫描程序的跨平台构建调整。
- Linux `online_scan` 启动入口、ARM64 GUI/扫描构建脚本和依赖同步调整。
- 重建器增量更新 `rotary_icp_live.ply`；GUI 一键 360° 任务启动后立即打开预览，并根据进程输出刷新点云。
- 新增的配准/单帧/阶段验证脚本，以及当前工作区下的报告和结果目录。

上述内容仍处于工作区状态。虽然 ARM64 README 已记录交叉编译和板端自测成功，但交接者应针对**当前源码状态**重跑适用构建和测试，再将其作为发布基线。实时窗口在 Jetson 图形会话下打开、随扫描更新及长时间运行性能尚无完整实机验收记录。

交接风险：`drivers/CAMERACtrl/include/pylon_camera_compat.h` 被根目录 `.gitignore` 的全局忽略规则排除，目前只存在于本机且未跟踪；相机源码已引用它。若不先明确纳入版本管理，干净检出缺少该头文件，Linux/Windows 相机驱动构建都可能失败。

## Jetson 硬件现状与未解决问题

用户最近一次提供的 `lsusb` 输出包含：Basler 相机 `2676:ba02`、Cypress DLP3010EVM-LC `04b4:000a`、两个 CP210x USB-UART `10c4:ea60`。用户反馈相机可用；投影仪连接报 I²C 失败；逐个尝试串口均未收到数据。USB 枚举只证明设备被 USB 总线发现，不能证明 DLP I²C 事务或 UART 协议正常。

尚未确定的问题：

- DLP I²C：需要结合 GUI 连接阶段日志和 Cypress 返回码，区分设备占用、USB 接口选择、I²C 配置/时序、板端权限或线缆/供电问题。此前 Windows 上的 Cypress ABI 与只读回读修复不能直接证明 Jetson Linux 通信正常。
- 串口：先用 `/dev/serial/by-id/`、`udevadm info` 和内核日志将两个 CP210x 映射到具体线缆/控制板，再核对设备节点权限、波特率、协议和 TX/RX 接线。当前“无接收数据”尚无根因结论。
- 相机：用户反馈可用；需在最终 Linux GUI/在线扫描版本确认自由运行触发默认值、真实 BMP 保存和长时间采集。
- 整机扫描：尚需实际运行一键 360° 任务，确认采集、逐组重建、增量配准、实时点云刷新、最终融合及停止/故障恢复的完整链路。

Jetson IP 会随网络变化。当前脚本通过 WSL SSH 主机别名 `jetson` 工作；交接时先检查 `~/.ssh/config` 的 HostName 和免密连接，不要把密码或私钥放进仓库。

## 建议交接顺序

1. 在提交任何东西前检查 `git status --short --branch`，保留现有修改；不要对整个工作区执行 `git add .`。`applications/reconstruction_cpp/reports/` 与 `results/` 中含大量验证资料或生成数据，先确认用途和体积再决定是否跟踪。
2. 在 WSL 依照 [ARM64 移植说明](3Drr-linux-arm64/README.md) 对当前工作区重新构建：先同步/刷新源码与目标依赖，再构建重建、GUI 和扫描程序，随后部署并运行板端无硬件测试。
3. 在 Jetson 图形会话运行 `~/3drr-arm64-validation/gui/run-gui.sh`，确认 Qt SerialPort 等动态依赖、主窗口启动和点云预览窗口更新。不要在 x86_64 WSL 执行 ARM64 二进制。
4. 分别排查 DLP I²C 和 CP210x 串口；先做只读/接收验证，再进行投影输出或短时运动。取得完整日志后再修改驱动或协议参数。
5. 硬件基础链路通过后，做小组数在线扫描，再做完整旋转扫描；检查 `pipeline_run.json`、`scan_run.json`、注册状态、实时/最终 PLY、点数与耗时。最后再评估 Jetson CPU/内存负载和 GUI 刷新频率。
6. Git 当前在 `main`。本次整理前，本机相对 `origin/main` 超前 3 个提交（`8809bb3`、`9172760`、`1d799cc`）；工作区另有未提交源码和本地报告/结果。`pylon_camera_compat.h` 也未跟踪且被忽略。项目 [AGENTS.md](AGENTS.md) 禁止自动推送 `main`；提交或推送前先按该文件重新核对分支、差异、提交范围和远程状态。

## 验证边界

本次只核对仓库文档、Git 状态和已有测试记录，并新增本进度文档；没有编译、启动 GUI、运行测试程序或连接 Jetson 硬件。本文中的测试结论均引用已有报告，硬件现状来自用户反馈。继续开发时应以最新实测日志和当前 `git status` 更新本文。

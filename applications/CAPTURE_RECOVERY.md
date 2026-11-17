# 采集完整性与自动恢复

Windows 与 Jetson 共用相机驱动和恢复逻辑。当前 GUI 使用的单组采集 `capture_once`、多视角采集 `rotary_scan` 均默认启用，无须增加界面设置。

## 正常采集

- 保持原有曝光、LED 电流、图案顺序、平台运动和稳定等待参数。
- 相机支持时，查询实际等待触发状态；就绪即继续，没有新增固定延时。
- 顺序接收整组图像到独立内存，再保存 BMP。相机缓冲从 10 调整为至少 20，按组大小增加，最多 64。
- 检查坏帧、SDK 跳帧、有效 Block ID 连续性、有效时间戳顺序、像素格式和图像尺寸。USB Block ID 的 0 是有效值；不支持的 ID/时间戳允许缺省。
- 保存后检查每张 Mono8 BMP 的头部、尺寸和数据长度。全部成功才将图片移入组目录，最后发布 `capture.ready`，供流水线消费。

正常组增加的是状态查询、文件校验和同一文件系统内的移动，不新增固定等待。先接收再保存减少了磁盘写入对取帧的干扰，但实际每组耗时仍需实拍计时。

## 失败恢复

每组最多尝试 3 次，包含首次采集。原位重拍整组，不补拍单张，不改变组号，不执行下一次转台动作。

1. 第一次失败后，停止相机取帧、关闭触发输出，复位投影序列并重新加载图案顺序表。
2. 第二次尝试仍失败，第三次重新打开相机、恢复原相机参数，再准备投影、重拍整组。
3. 三次均失败时，在原组目录发布 `capture.skipped`，记录跳过原因，继续下一个原计划姿态；不改变组号。只要有可用组，流程继续重建、配准和最终融合。全部组均跳过时返回失败。

保存失败直接结束，避免磁盘空间不足时反复重拍。取消请求也直接停止，不转成跳过。投影启动及触发输出命令的失败返回值会参与重试判断。

流水线将显式跳过的组记为 `Skipped`，不等待其图片、不创建空配准组。例如第15组跳过，使用第1–14组、第16–24组各自的原始组号和 `capture_schedule.csv` 姿态。在线和离线重建、Windows/Linux 回放均识别该标记。`pipeline_run.json` 保留预期24组，并记录 `reconstructed`、`skipped` 和 `captureComplete`；任务完成与数据是否齐全分别记录。没有跳过标记的缺失图片仍作为异常处理。

每次尝试使用新建的 `.capture_attempt_N` 目录，失败图片清除，仅保留小型诊断文件。已有尝试目录不覆盖。成功完成标记最后发布，避免旧图片、失败图片与本轮结果混合。

## 超时与停止

取帧默认每次等待不超过 100 ms，并检查取消请求。首帧默认限时 5 s，后续连续无帧默认限时 3 s，整组限时 30 s，可通过 `CameraParams::captureTimeouts` 调整。这些是等待上限，正常取到图像立即返回。

停止请求生效后不再重试，并执行设备释放。100 ms 是取帧等待的轮询上限，设备命令、正在进行的单张写盘和释放操作也需要时间，不等于整个停止流程固定在 100 ms 内结束。

`capture_diagnostics.csv` 记录帧号、相机时间戳、接收/保存数量、接收/保存耗时和失败原因。正常组位于组目录，失败尝试保留在对应临时目录。

## 实现与验证

- `drivers/CAMERACtrl/include/capture_sequence.h`：整组接收、超时、取消和帧序校验。
- `drivers/CAMERACtrl/include/camera.h`、`src/camera.cpp`：SDK 取帧、缓冲、就绪查询及保存诊断。
- `applications/capture_retry.h`：尝试隔离、有限重试、BMP 校验和完成标记发布。
- `applications/PST16_CyclicGC/cpp/capture_once.cpp`、`applications/rotary_scan/main.cpp`：原位重拍及第三次重新初始化。
- `drivers/DLP3010Ctrl/include/dlp_control.h`、`src/dlp_control.cpp`：启动/触发命令状态与序列复位。
- `applications/capture_completion.h`：完整组及跳过组协议。
- `applications/reconstruction_cpp/ICP_reconstruction.cpp`、`pipeline_tests.h`：流水线跳组、原始姿态映射和完成判断。
- `applications/rotary_scan/online_scan.cpp`、`online_scan_linux.cpp`、`test_skip_replay.py`：两端回放跳过协议及测试。
- 两个采集工程的 `CMakeLists.txt` 与 `applications/capture_recovery_test.cpp`：离线回归。

2026-11-17：Windows 两个 Release 采集入口编译通过，采集 CTest 2/2、多视角 CTest 3/3、后端 CTest 3/3 通过。现有 WSL 工具链完成 ARM64 交叉编译，Jetson 候选目录及正式目录运行恢复模拟、单组 CLI、多视角图案/姿态计划检查。模拟覆盖 14/16 缺帧后整组重拍、无触发、坏帧、帧号跳变、取消、三次失败、旧尝试隔离、保存失败不发布、BMP 尺寸不一致和正常路径无额外轮询等待。

跳组功能同时更新最新 GUI 所调用的 `online_scan`、保留 CUDA 的原生 `ICP_reconstruction`，以及 `applications/PST16_CyclicGC/cpp/build/capture_once` 和 `applications/rotary_scan/build/rotary_scan`。备份及验证记录位于 `~/3drr-arm64-validation/capture_skip_20261117/`；GUI、标定和设置保持原值，CUDA 后端保留既有 CUDA12.6、架构87和算法参数。本轮没有实际投影、平台运动或硬件扫描。

2026-11-17 跳组回放：使用此前实拍的24组旧图，明确跳过第15组，实际完成第1–14组和第16–24组共23组重建，23/23配准成功、未解决0，输出920,674点，程序退出0。首组缺失、连续缺组和末组缺失的旧图子集也完成融合，输出报告中的组号保持原值。全24组均跳过时退出2、无最终点云；未标记的缺失组仍报异常。验证在独立目录以符号链接引用旧图，未重新采集或修改原图。Jetson原生CUDA构建及4项CTest通过。

# 项目进度与交接记录

更新日期：2026-10-27

项目：结构光三维重建与旋转扫描系统

## 2026-10-27 CUDA 相位解码与重建缓存加速

按用户要求开始利用 Jetson GPU。保留现有采集、运动、深度/点云滤波、ICP、位姿与融合算法；本轮新增可选 CUDA 18 帧 Mono8 相位/Gray 码解码，包含原有饱和、置信度、边界恢复及光学质量判断。CMake 默认仍不要求 CUDA；启用后运行时 `--reconstruction-backend auto|cpu|cuda` 默认 auto，有可用 GPU 时选 CUDA，无可见 GPU 时回退 CPU，显式要求 CUDA 则在不可用时报错，分配/内核执行失败不会静默吞掉。

原 CPU 解码保留为对照。CUDA 使用由相同 CPU 运算生成、进程内复用的有限 Mono8 差值/Gray 索引查表，避免 CUDA/libm 末位误差使点跨越体素边界；没有启用 fast math、降低精度或放宽质量阈值。标定数据在每个 reader 中缓存，相机射线按有效像素惰性缓存、相机内参/畸变变化时失效；`--no-reconstruction-cache` 可恢复流式标定及逐点射线计算进行对照。4096×3000 时标定缓存约 246 MiB、射线约 94 MiB，CUDA 查表约 66 MiB 并保留 CPU 源副本，另有图像和工作缓冲。

每组新增 `[Timing]` 日志及输出目录下的 `reconstruction_timings.csv`，分开记录读图、其他相位工作、CUDA 启动/同步区间、标定/深度计算、深度滤波、投影、验证数据导出、点云滤波及函数总耗时。其他相位工作包含打包、查表初始化、分配、传输及可选质量图导出；CUDA 区间嵌套在其中，不能重复相加。首组包含惰性初始化；排队、函数外的图像/点云导出、ICP、融合等仍以流水线报告为准。GUI 原“耗时”列的混合计时逻辑未改。

在同一 Jetson Orin NX、CUDA 12.6、现有 OpenCV/PCL/HDF5 和标定上，以现有大卫数据的 group_001、group_007、group_013 进行离线对照，没有连接或移动设备。原部署后端、CPU 无缓存、新 CPU 缓存、CUDA 缓存四种模式下，三组相位/深度有效掩膜和 float32 数组、原始点坐标、最终滤波 PLY 均与原后端一致；滤波后点数分别为 106751、95667、109954。初版直接使用 GPU 数学函数时发现过一个点的体素归属差异，已通过上述 CPU 等价查表修正，最终对照不存在该差异。

三轮顺序回放，关闭原图、深度图、验证数据和点云导出，使用已预热的系统文件缓存，包含首组初始化：

| 模式 | 平均单组重建函数耗时 | 三组平均进程墙钟耗时 |
| --- | --- | --- |
| CPU，流式标定、无射线缓存 | 3.398 秒 | 10.224 秒 |
| CPU，标定/射线缓存 | 2.643 秒 | 7.970 秒 |
| CUDA 相位解码，标定/射线缓存 | 1.701 秒 | 5.195 秒 |

本轮代表性数据的单组重建约提速 2 倍，不等于新的 24 组整机扫描加速倍数；并行采集/配准下的争用和完整扫描耗时尚需用户下一次实扫确认。当前 GPU 解码以外的标定深度计算、滤波及配准仍在 CPU 上，未宣称全部 CUDA 化。

验证：最终 Windows VS2022 Release 构建及原 3 项 CTest 通过；最终 Jetson 原生 CUDA Release 构建及 4 项 CTest 通过，新增测试覆盖 CPU/CUDA 相位精确一致、质量门限、Gray 恢复、饱和、随机输入及不整除线程块。离线单组流水线工作线程自动选择 CUDA 通过；隐藏 GPU 的 auto 模式回退 CPU、显式 cuda 模式拒绝通过，两种成功路径的点云 SHA-256 均与原后端一致。修改的 Bash 构建脚本语法检查通过。未执行新的真实硬件扫描或标准件精度验收。

已确认既有扫描后端空闲，原子更新 Jetson `~/3drr-arm64-validation/gui/applications/reconstruction_cpp/build/ICP_reconstruction`，旧版备份为同目录 `ICP_reconstruction.before-cuda-20261027_162720`。构建和部署文件 SHA-256 均为 `4009a85cba3fc55e491532e3da56c9970c729be645c041adf43d0575e0df4086`；正式路径下的 GPU 差异自测通过。GUI 下次启动任务即可调用新版，无需重启 GUI。后续普通 CPU 交叉构建/部署仍可能覆盖该程序，应核对 CSV 的 backend 列。

实际维护文件：`applications/reconstruction_cpp/{ICP_reconstruction.cpp,cuda_phase.h,cuda_phase.cu,CMakeLists.txt,CUDA_ACCELERATION.md}`、`3Drr-linux-arm64/scripts/build-reconstruction.sh`（同步 .cu）、根 `.gitignore` 精确例外及本进度文档。构建、三轮计时、原始对照产物和部署脚本留在板端 `~/3drr-arm64-validation/cuda-validation/` 与本地 `applications/reconstruction_gui/build/cuda-update/`，不提交数据、SDK 或二进制。只提交本任务可明确区分的增量；其他既有修改保留，main 按 AGENTS.md 不自动推送。

## 2026-10-27 Jetson 首次完整 24 组硬件扫描结果核查

用户确认串口修复后已进入采集/重建，随后完成一键多视角扫描。本轮通过 SSH 只读检查 Jetson `~/3drr-arm64-validation/gui/applications/reconstruction_gui/once_rotary/` 中的点云、JSON/CSV 报告及 `采集配准1.png`、`采集配准2.png`，没有再次启动采集、投影或旋转台运动，没有修改算法或界面代码。

实际产物与报告核对结果：

| 项目 | 本次实测结果 |
| --- | --- |
| 流水线完成状态 | finalized/complete 均为 true；流水线及最终融合退出码均为 0 |
| 逐组重建/配准 | 重建 24/24、配准 24/24，未解决组 0，回溯恢复组 0 |
| 全流程耗时 | 后端流水线报告为 101.595 秒，不含人工操作与 GUI 启动时间 |
| 逐组重建计算耗时 | 平均 3.640 秒，范围 3.536–3.856 秒，24 组累计 87.367 秒 |
| 并行阶段 | 第 17.414 秒启动增量配准；重建在第 93.603 秒结束，增量配准线程在第 98.239 秒结束；各阶段重叠，不能将耗时直接相加 |
| 最终点云 | `rotary_icp_merged.ply`，532,582 点；融合输入合计 2,739,470 点 |
| 点云坐标包围盒尺寸 | 121.459 × 85.456 × 141.795 mm，仅为输出坐标范围，不代表物体标称尺寸 |
| 入选配准边 | 23 条均通过本次参数阈值；平均/最大验证 RMSE 为 0.2145/0.2581 mm，最小双向重叠率为 78.56% |

本轮实际运行产物检查脚本：检查 24 组完成状态、入选配准边阈值、位姿刚体矩阵及参考关系无环、行向量约定下的相邻/全局变换累积、融合输入点数合计，以及真实二进制 PLY 的点数、有限坐标和包围盒与 JSON 一致。变换累积最大绝对误差约 `5.97e-13`，上述可执行检查通过。本轮只更新文档，未重新编译程序。

计时口径问题已确认：GUI 当前在下一组采集开始时就结束上一组计时，因此截图中多数 2.7 秒及部分 4.1 秒主要反映采集间隔；最后一组没有下一组事件，直到后续重建完成才结束计时，包含队列等待等时间，显示 18.3 秒。第 24 组实际重建计算为 3.536 秒。后续若优化或修正界面计时，应分别展示采集、排队、重建、配准耗时。本次没有改动该逻辑。

性能基线：本次重建 workers=1，配准 candidateThreads=2，仍使用既有 CPU 重建/配准链路，未启用 CUDA。重建累计计算约占流水线总时长的 86%，且后续组排队时间增大，提示应优先分析重建阶段；这是报告推断，不能替代各计算步骤的性能采样。

验证边界：本次已具备真实整机完整扫描产物，替代此前“尚未完整扫描”的阶段状态；但不等于绝对精度或长期稳定性验收。本次未保存逐组点云、原始图像和深度图，不能独立重新融合或重建，也未进行标准件尺寸比对、完整点云外观验收或重复扫描。配准残差不能视为扫描绝对精度。报告内仍保留原 `applications/image_saved/once_rotary` 绝对输出路径，核查以用户当前存放目录中的实际文件为准，没有改写报告路径。

下载的报告、截图、点云、检查脚本及生成的 `verification_summary.json`、`group_timings.csv` 均保留在本地忽略目录 `applications/reconstruction_gui/build/full-scan-verification/`，不提交实验数据。本轮仅提交本节及历史结论标题的文档增量，其他既有修改继续保留；当前分支 main，依照 AGENTS.md 不自动推送。

## 2026-10-27 一键多视角扫描串口路径修复

用户提供的两次扫描日志均在 `[SerialPort] Failed to open ttyUSB1` 后退出：采集退出码为 1，24 组全部 Cancelled、重建 0/24，尚未进入真实重建或 ICP。GUI 能手动打开同一串口，是因为 Qt 接受 `ttyUSB1` 简称；Linux 扫描驱动此前直接调用 `open("ttyUSB1", ...)`，把它当作工作目录下的相对文件，而不是 `/dev/ttyUSB1`。

本轮最小修改：

- `drivers/PLATFORMCtrl/src/platform.cpp`：仅在 Linux 串口打开入口将无路径分隔符的名称补为 `/dev/<名称>`，保留完整设备路径、by-id 路径及带路径分隔符的相对路径；失败日志追加实际打开路径、系统错误和 errno。Windows 串口分支及采集、运动、重建和配准算法不变。
- `drivers/PLATFORMCtrl/tests/serial_port_path_test.cpp`、该驱动 `CMakeLists.txt`：新增 Linux CTest，使用真实伪终端和限定测试路径的 open 包装器，覆盖串口简称、完整路径、by-id、相对路径及缺失设备错误；不访问真实硬件，也不发送运动命令。
- 根 `.gitignore`：精确允许跟踪新测试；本进度文档记录定位与验证结果。

验证：WSL GCC 原生 CTest 1/1 通过；同一回归测试在旧版实现上按预期失败，确认覆盖本次缺陷。ARM64 扫描构建通过，Windows VS2022 Release 的旋转/在线扫描构建通过；存在原有未使用参数警告，没有通过更改协议或 SDK 掩盖问题。

修复后的 `rotary_scan` 已部署到 Jetson `192.168.1.106` 的 `~/3drr-arm64-validation/gui/applications/rotary_scan/build/`，原程序按 `rotary_scan.before-serial-path-fix-*` 备份。部署前后 SHA-256 一致；板端伪终端回归通过。确认 ttyUSB1 未被占用后，分别以 `ttyUSB1`、`/dev/ttyUSB1` 打开并关闭真实串口均通过，没有发送任何字节、投影或运动命令；尚未重新执行完整 24 组硬件扫描。

GUI 的“一键多视角扫描”会在下次启动任务时调用更新后的后端，无需重启 GUI。此前失败结果目录已有 `pipeline_run.json` 等报告，因此继续拒绝复用非空目录是数据保护行为；重试应选新的空结果目录，不能为重试而自动删除旧报告。原采集退出/取消处理保持不变。

本地构建、测试和部署日志位于 `applications/reconstruction_gui/build/serial-path-fix/`，均不提交。当前分支 main；仅提交本轮可明确区分的驱动修复、测试及文档增量，其他既有修改继续保留，按 AGENTS.md 不自动推送。

## 2026-10-26 重建页排版与标题调整

按用户示意图调整“重建算法”页下半区：左列上方为“数据导出配置”、下方为“终端输出”，右列“逐组处理状态”覆盖左侧两块的完整高度。左右列等宽，左列上下按相同伸展系数分配；全部 153 个原有控件及其 objectName 保留，导出选项、逐组查看按钮和扫描处理逻辑不变。页眉中文副标题文字清空并隐藏，英文标题与图标保留。

本轮修改文件为 `applications/reconstruction_gui/main_window.ui`、`main_window.cpp`、`hardware_controls_test.cpp`、`main.cpp`、`resources.qrc`，以及本进度文档。截图检查还发现 Jetson 当前 Qt 部署不能解码 ICO，因此将 Qt 全局/窗口图标改用同一画面的内嵌 PNG，Windows EXE 的原生 ICO 资源保持不变。

验证：Windows VS2022 Release 和 ARM64 GUI 构建通过；Windows GUI CTest 7/7、Jetson 六项无硬件测试及离屏启动通过。在 Windows 和 Jetson 上分别渲染 1360×900、1920×1080 的真实 Qt 控件截图，检查左右区域对齐、上下关系、副标题隐藏与图标可解码；确认所有原有控件名称及类型一致。

开发过程中，初版布局迁移的控件提取问题已由控件集合检查发现并修正，最终重新构建通过。首次直接执行 Windows 截图测试遗漏 `QT_QPA_PLATFORM_PLUGIN_PATH`，引发用户看到的 Qt 平台插件弹窗；之后指定现有 Qt 安装的 `plugins/platforms` 路径，截图与全部测试均通过，没有重装 Qt 或修改系统环境变量。

截图模式为 `hardware_controls_test --reconstruction-screenshot OUTPUT.png WIDTH HEIGHT`，Windows 离屏执行时需同时设置 `QT_QPA_PLATFORM=offscreen` 和匹配 Qt 安装的 `QT_QPA_PLATFORM_PLUGIN_PATH`。本地截图和日志保留在 `applications/reconstruction_gui/build/layout-update/`，其中 `reconstruction-*.png` 为 Windows 截图，`reconstruction-layout-*.png` 为 Jetson 截图；均不进入 Git。

新版已部署到本次 Jetson `192.168.1.106` 的既有验证目录。没有连接设备、投影或移动旋转台，未运行硬件扫描；仍运行的 GUI 需退出重开才加载新布局。本轮只提交可明确区分的界面改动，之前未提交的硬件和配准源码继续保留。分支为 main，按 AGENTS.md 不自动推送。

## 2026-10-26 Windows / Jetson 统一图标

按用户指定的本地 `applications/reconstruction_gui/GUI_new.jpg`（2000×2000）生成完整画面的 `GUI.ico` 和 `GUI.png`。ICO 包含 16、24、32、48、64、128、256 像素尺寸，PNG 为 512×512；原 JPG 保留本地，不随本轮提交。

本轮图标改动文件：

- `applications/reconstruction_gui/GUI.ico`、`GUI.png`：统一的应用图标素材。
- `applications/reconstruction_gui/main.cpp`：设置 Qt 全局应用图标，供窗口、任务栏及对话框使用；Linux 设置稳定的 desktop ID。
- `applications/reconstruction_gui/app_icon.rc.in`、`CMakeLists.txt`：将同一 ICO 嵌入 Windows EXE，并声明图标依赖。
- `3Drr-linux-arm64/deploy/gui/org.3drr.Scanner.desktop.in`、`install-gui-desktop.sh`、`run-gui.sh`：当前用户的 Jetson 桌面/应用菜单启动器、hicolor 图标安装和窗口身份匹配。
- `3Drr-linux-arm64/scripts/deploy-gui.sh`：部署 PNG 和启动器安装文件，自动完成当前用户图标注册，不使用 sudo，不启动扫描。
- `3Drr-linux-arm64/tests/host/test_gui_deployment.py`：扩展原部署回归，检查图标内容一致、含空格路径的启动器参数、桌面条目及可执行权限。
- 根 `.gitignore`：仅为本轮新增维护资源和模板增加精确例外；本进度文档记录结果。

验证结果：Windows VS2022 Release 与 ARM64 GUI 构建通过；Windows EXE 的 RT_GROUP_ICON/RT_ICON 七种尺寸与新 ICO 数据逐字节一致；Windows GUI CTest 7/7、主机部署回归 5/5、Jetson 六项无硬件测试通过。Windows 隐藏启动/退出及 Jetson offscreen 启动/退出通过，均未连接或移动设备。

新版已部署到本次 `192.168.1.106` 的 `~/3drr-arm64-validation/gui/`。Jetson 当前用户的桌面与应用菜单 `.desktop` 均通过 desktop-file-validate；部署 PNG 与 hicolor 注册图标 SHA-256 一致。Windows 当前用户的桌面和开始菜单已创建同名快捷方式，图标取自新 EXE，已通知系统刷新图标。此前没有发现本软件的旧桌面/菜单快捷方式。

日志：Windows `applications/reconstruction_gui/build/icon-update/{windows-build,windows-tests}.log`，WSL `/tmp/3drr-icon-{build,target}-20261026.log`。本轮未执行真实设备扫描，也未对仍运行的旧 GUI 强制关闭；重新打开应用后加载新图标。

图标任务与先前未提交的硬件/配准改动分开处理，仅暂存本轮可明确区分的图标文件和增量；原有工作区修改继续保留。分支仍为 main，依照 AGENTS.md 不自动推送。

## 此前阶段结论（完整扫描状态以 2026-10-27 最新记录为准）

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

兼容头文件保护：本轮已为 `drivers/CAMERACtrl/include/pylon_camera_compat.h` 增加精确的 `.gitignore` 例外，使其能够出现在 Git 未跟踪文件列表中。该头文件属于进入任务时已有的本地内容，依照 AGENTS.md 不随本轮自动提交；仍需与其他既有 Linux 兼容改动一起审查入库。在此之前，干净检出缺少该文件的风险尚未完全消除。

## 2026-10-26 本轮继续推进

本轮保留了进入任务时已有的全部源码修改、未跟踪脚本、报告和实验数据，没有修改 ICP、重建、采集协议或 GUI 业务逻辑。

修复 `scripts/deploy-gui.sh` 只部署 GUI、缺少任务后端的问题。部署包现在按 GUI 和 Linux online_scan 的路径查找规则放置四个后端：

~~~text
~/3drr-arm64-validation/gui/
  applications/reconstruction_gui/              GUI 根目录识别标记
  applications/reconstruction_cpp/build/ICP_reconstruction
  applications/static_scan/build/static_scan
  applications/rotary_scan/build/{rotary_scan,online_scan}
~~~

部署前检查 GUI、六个测试程序和四个后端是否可执行、是否为 AArch64；缺少程序或架构不符时在 SSH 连接前退出。`verify-gui.sh` 同时检查四个后端的动态依赖，并保留原有六项无硬件测试。此脚本不启动采集、投影或运动。标定 MAT、相机 YAML、SDK 和实验数据不随包自动复制，实际重建前需在 GUI 中选择目标板上的有效标定文件。

实际执行的验证：

| 验证 | 本轮结果 |
| --- | --- |
| WSL ARM64 `build-reconstruction.sh` | 重新配置与增量构建通过，ELF 架构检查通过 |
| WSL ARM64 `build-gui.sh` | 重新配置与增量构建通过，GUI 与六个测试目标架构检查通过 |
| WSL ARM64 `build-scanners.sh` | 静态/旋转/在线扫描重新配置与增量构建通过，三个目标架构检查通过 |
| Windows MSVC x64 Release | 重建、GUI、相机驱动、static_scan、rotary_scan、online_scan 构建通过 |
| Windows 重建 CTest | 3/3 通过：队列、合成配准、扫描恢复 |
| Windows GUI CTest | 7/7 通过，含 5 项 CLI 测试、控件测试和真实 OpenGL 渲染测试 |
| 部署脚本 `bash -n` | 两个修改脚本通过 |
| 主机部署回归测试 | 5/5 通过；模拟 SSH/目标架构/动态加载器，使用真实 rsync 复制到隔离临时目录；覆盖目录布局、缺少后端、缺少 GUI 测试、错误架构及后端缺库拒绝 |
| Jetson SSH | 别名 `jetson` 连接返回 `No route to host`，未进行本轮板端部署或自测 |

Windows GUI 和静态采集首次在受限环境以并行 MSBuild 构建时持续无输出，已仅停止本轮对应进程及其子进程；在受限环境外沿用相同 VS2022 配置、以单进程构建重试成功。没有更换编译器、Qt、PCL 或 SDK。重建构建仍有现有 PCL/索引类型转换警告，未为消除警告修改算法。

Windows 日志保留在对应应用的忽略目录 `build/` 下：`build-current-20261026.log`、GUI/静态采集的 `build-current-retry-20261026.log`，以及 GUI/重建的 `ctest-current-20261026.log`。WSL 构建日志为 `/tmp/3drr-{reconstruction,gui,scanners}-20261026.log`，属于临时本地记录，不进入 Git。

主机部署测试可在 WSL 仓库根目录复现：

~~~bash
python3 3Drr-linux-arm64/tests/host/test_gui_deployment.py
~~~

本轮没有重放真实图像、没有在 Jetson 执行新二进制，也没有验证 Jetson 图形会话、DLP I²C、串口接收或真实扫描。当前下一步是恢复 `jetson` SSH 连通性，再执行现有构建/部署/板端验证脚本并检查图形会话，之后按下文顺序排查硬件。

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
6. Git 当前在 `main`。本轮开始时，本机相对本地记录的 `origin/main` 超前 4 个提交（`8809bb3`、`9172760`、`1d799cc`、`c718da0`），没有通过 fetch 确认远端最新状态；工作区另有未提交源码和本地报告/结果。本轮只提交忽略规则、部署修复、对应测试和本进度文档，已有兼容头文件及其他既有修改继续保留在工作区。项目 [AGENTS.md](AGENTS.md) 禁止自动推送 `main`；需先建立或切换到已确认的个人开发分支，再核对远程状态。

## 验证边界

最初整理本文件时只核对了仓库文档、Git 状态和已有测试记录。2026-10-26 的后续实际构建与测试范围以上方“本轮继续推进”为准；之前章节中的历史验证仍引用已有报告，硬件现状来自用户反馈。构建和合成测试通过不等于真实配准质量或硬件整机验收通过。继续开发时应以最新实测日志和当前 `git status` 更新本文。

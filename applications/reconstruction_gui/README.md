# Structured Light 3D Scanner GUI

这是按 `概念图.png` 和 `概念图.drawio` 整理的 Qt Widgets 界面。界面使用白色和天蓝色配色，主窗口分为“硬件驱动”“重建算法”“参数配置”和“点云预览”四页，分别承载设备控制与采集计划、标定与重建任务、统一的采集/重建参数配置，以及内置的点云查看。

标定文件位于“重建算法”页顶部。单组采集、单组重建、单视角采集与重建、全周采集、已有多视角数据重建和全周采集与重建分别在对应任务卡中选择输入或输出目录。扫描计划位于“硬件驱动”页的采集区；数据导出配置仍位于“重建算法”页。独立的“参数配置”页按相机、投影仪、舵机、重建、ICP 配准与融合分区，逐项显示默认值、可写范围、写入值、当前值和写入反馈。“重建算法”页不再重复显示重建与融合参数，分组状态表占用更宽的结果区域。数据导出配置按单视角和多视角分组显示，采用三行两列布局。页面本身不使用滚动区域，较长的日志和 24 组状态表保留各自的内部滚动条。

相机设备列表、刷新、连接、断开和实时预览位于同一行；触发模式、触发源、触发边沿分别独立一行。相机预览保持 4096:3000 比例。投影仪仅保留 Trigger Out 2 输出使能，不再显示触发模式选择。“投影与运动演示”改为扫描计划内的独立按钮，按当前计划演示投影和运动，不连接相机、不采集图像。

运动平台控制按串口助手的四区布局组织：左上接收区、左下发送区、右上串口配置、右下接收区配置。串口默认 COM3、115200、8 数据位、1 停止位、无校验；接入后端后实际枚举端口，COM3 只是默认首选。平台采用独立工作线程；打开串口不发送运动指令，手动 PAN 命令按设定时长自动停止，停止和关闭串口会发送零速度并保持最近摇臂角度。摇臂角度命令也通过原 10 字节帧发送。接收区支持 HEX 或文本显示，文本编码默认 GBK，并保留跨串口数据块的多字节字符；“清空接收”只清空显示。

相机后端使用现有 Basler Pylon USB SDK，可枚举、连接和断开相机，应用曝光与触发设置，按 4096×3000 Mono8 预览，并保存单张 BMP。投影后端使用现有 DLP3010/DLPC3478 驱动，可连接、加载闪存图案表、控制 Trigger Out 2、单次或循环播放及停止投影。相机、投影仪和串口分别在独立工作线程中运行；应用启动只枚举相机和串口，不自动连接设备或发送运动命令。

“停止当前采集或演示”可停止硬件页的相机预览/等待中的单帧、云台运动和投影。任务区按钮已连接到现有后端程序：单组采集运行 `static_scan`，旋转采集和投影演示运行 `rotary_scan`，单组与已有多组重建运行 `ICP_reconstruction`，单视角一键任务先采集再重建，360°并行扫描任务运行 `online_scan`。360°并行扫描任务先并行采集与逐组重建；第三组重建完成后启动增量 ICP，与后续采集和重建并行，待配准组由后续视角回溯。采集和重建队列结束后，最终融合复用已验收位姿；缺少完整 `capture_schedule.csv` 时会记录原因并回退到队列结束后的常规配准。单视角重建可选择任意名称的文件夹，只要其中有完整的18张规定BMP图像（black/white、6组Gray码及其反码、4张相移图）；也可选择仅包含一个完整采集文件夹的上级目录。存在多个完整采集子目录时需选择具体目录。两个“一键采集与重建”任务会自动创建本次采集目录，不要求选择图像输入路径；“保留单视角采集原图”控制单视角任务的图像留存，“保存多视角原始图像”控制全周任务的图像留存，关闭时只清理本次 GUI 自动创建的采集输入目录。重建结果仍写入各任务的结果目录。程序通过独立进程访问相机、投影仪和平台；启动硬件任务前会停止预览/投影、停止运动并释放 GUI 的设备连接。标准输出和错误输出会回显到日志，扫描组进度会更新状态表，状态栏显示增量注册进度；协作停止在当前采集组或重建检查点生效，已有结果和失败诊断会保留。重建成功后会自动打开最终 PLY 预览，并登记可用的逐组 PLY。软件不具备云台位置反馈。全局操作位于“文件”菜单：“打开点云文件…”选择本地 PLY；“保存界面设置”和“加载界面设置”管理界面参数、路径与窗口布局，不保存重建结果。

“点云预览”页可以直接打开本地 PLY，无需安装外部点云软件。点击页内“打开 PLY…”选择文件，也可在路径框输入路径后按回车。“文件”菜单的打开点云、逐组“查看”和重建结果自动预览统一进入这一页；切换到其他页后点云仍保留，扫描过程的实时刷新不会抢回页签。`MainWindow::showPointCloudPreview()` 负责选择预览页并加载 PLY，`MainWindow::setGroupPointCloudPath()` 为组状态表登记某组 PLY，登记成功后该组的“查看”按钮会启用。内置视图使用 PCL 异步加载 ASCII/二进制 PLY，并通过 Qt OpenGL 绘制点云；支持左键旋转、右键平移、滚轮缩放、重置视图、坐标轴、深度/原始 RGB/单色着色、点大小和截图。加载失败会清除旧点云并显示原因。打开融合结果时，如果同目录的 scan_run.json 保存了可用的逐组点云和全局位姿，还可切换查看单组或全部已注册组；融合点云保持原坐标，逐组局部点云按报告的行向量位姿变换一次。预览显示最多抽样 200 万点，原始 PLY 不变。Windows 与 Linux aarch64 共用此页面，运行时需要可用的 OpenGL 图形会话。

“数据导出配置”第一行右侧的“保留单视角相位、深度和有效掩膜”默认关闭，对“已有图像重建”和“单视角采集与重建”生效。勾选后在所选结果目录的 `group_maps/<组名>/` 保存 `absolute_phase_raw16.png`（16 位，相位 rad×100）、`depth_raw16.png`（16 位，相机 Z 深度 mm×100）和 `valid_mask.png`（0/255 深度有效掩膜）。它独立于原图保留和多视角导出选项，随界面设置保存/加载；关闭时显式禁用本次单视角地图导出，不删除已有结果。只采集图像的任务尚未重建，不会产生这些地图。

重建页的数据导出选项、融合体素和配准模式已作为命令行参数传给 `ICP_reconstruction`；全周一键任务经 `online_scan` 转交相同参数。单视角地图开关使用现有 `--save-group-maps` / `--no-save-group-maps`；多视角导出选项分别控制多视角原图、相位/深度/掩膜、逐组后处理点云和候选配准诊断。融合体素尺寸用于最终融合降采样；自动模式使用扫描计划姿态并采用自由 ICP，显式约束轴或自由配准时也保留姿态元数据作为候选初值。逐组状态表的耗时列显示各组局部重建耗时，或在线队列任务的逐组处理耗时。

## 在 Qt Designer 中编辑

选择相机触发源 `Software` 时会自动把触发模式设为开启；软件触发按钮仍需相机已连接且参数应用完成才启用。若手动关闭触发模式，该按钮会禁用。禁用按钮统一显示为浅灰底、灰字，并取消悬停高亮。

触发延时按相机节点的实际范围限制，关闭触发或节点不可写时输入框禁用。旧设置超出设备范围时会限制到设备允许值并记录请求值与回读值，不会因为这一项持续重连失败。修改参数失败时尝试恢复上次有效设置；只有恢复也失败或设备失联才释放连接。

投影仪连接失败时，日志显示 1/5～5/5 的连接阶段，以及 Cypress 底层函数、返回码或实际传输字节数。请先退出官方 GUI，再连接本软件，避免两个应用争用 USB-I2C。本轮已修正 Windows Cypress DLL 与头文件的布尔字段 ABI 不一致，真实设备的控制器 ID、工作模式和 LED 电流只读检查已通过。连接时还会检查读回时序，失败不会跳过验收。

投影仪控制区的“LED 电流”按钮打开独立窗口；“读取 RGB 电流”一次回读三个通道，三行设置按钮分别写入 R、G、B，范围为 305–2500 mA，低于 305 mA 时界面会提示最低有效电流限制。单组和旋转采集程序也采用 305 mA 作为默认目标，避免向投影仪请求低于有效下限的电流。显示的当前回读值由 DLPA3000 IDAC 码换算，受硬件步进影响会有少量量化误差；单路写入会先读取并保留另外两路的设备当前值，再轮询回读确认。写入要求投影仪已连接、先读取一次并停止投影；设置会保留到后续投影，但不会自动写入设备非易失存储。若回读与请求不一致，界面会显示请求值、实际值及 IDAC 码；控制器仍可响应时不会因此断开连接。

打开 `main_window.ui` 调整主界面，打开 `point_cloud_preview.ui` 调整独立点云窗口，打开 `led_current_dialog.ui` 调整 LED 电流窗口。尽量保留已有 `objectName`，因为 C++ 界面逻辑通过这些名称连接路径选择、设置保存和预览入口。`GUI.ico` 通过 `resources.qrc` 编译进程序。

## Windows 构建

当前配置使用 Qt 6.5.3 MSVC x64、Visual Studio 2022 和同架构的 PCL（common、io 组件）。先将 QT_ROOT 和 PCL_ROOT 环境变量设为本机 Qt 与 PCL 安装根目录（vcpkg 对应 installed/x64-windows），或直接传入 PCL_DIR/GUI_PCL_ROOT，再配置：

```powershell
cmake -S applications/reconstruction_gui -B applications/reconstruction_gui/build `
  -G "Visual Studio 17 2022" -A x64 `
  "-DCMAKE_PREFIX_PATH=$env:QT_ROOT;$env:PCL_ROOT" `
  "-DPCL_DIR=$env:PCL_ROOT/share/pcl" `
  "-DGUI_PCL_ROOT=$env:PCL_ROOT"
cmake --build applications/reconstruction_gui/build --config Release
```

如果 MSBuild 报 Windows SDK 用户目录访问错误，这是当前受限运行环境对 SDK 用户目录的访问限制；在普通本机 Visual Studio 开发者 PowerShell 中通常可直接重试，不需要修改工程或依赖版本。本次已使用现有 VS 2022 配置实际编译通过，输出为 `build/Release/reconstruction_gui.exe`。当前已接入的采集、在线扫描与重建后端也需要分别在各自的 `build` 目录完成构建后，GUI 才能启动对应任务。

Windows GUI 使用 Windows 子系统构建，直接双击上述 EXE 不再附带终端窗口，运行日志仍显示在界面中。若配置报告找不到 PCL，可把 `PCL_DIR` 指向含 `PCLConfig.cmake` 的目录，或把 `GUI_PCL_ROOT` 指向 PCL 安装前缀；构建后 `pcl_io.dll`、`pcl_common.dll` 和递归运行时依赖会复制到 GUI EXE 旁边。从已有 PowerShell 启动时，原 PowerShell 窗口仍保留。

Qt 运行库仍从安装目录部署，不复制到项目的 `third_party`：

```powershell
$env:QT_ROOT/bin/windeployqt.exe --release `
  applications/reconstruction_gui/build/Release/reconstruction_gui.exe
```

工程依赖 Qt Widgets、Qt SerialPort、Qt Core5Compat、Qt OpenGL/OpenGLWidgets、Qt Concurrent、PCL common/io、Basler Pylon 和现有 Cypress/DLP 驱动。Windows 构建会按 Release/Debug 配置递归复制所需 PCL DLL 到 EXE 旁边，包括 pcl_io.dll、pcl_common.dll 及其依赖，不需要把 PCL bin 加入全局 PATH。Qt DLL 和平台插件仍按上述 windeployqt 步骤部署。Qt Designer 的两个 `.ui` 文件继续由 CMake 自动生成代码。CMake/CTest 会构建无硬件协议、相机参数、投影读取时序与 GUI 控件单元测试；本轮也对各后端执行了 MSVC x64 Release 编译和重建自测。硬件采集、投影和转台运动仍须在设备上单独验证。

## 本轮界面验证

2026-10-21 使用现有 VS 2022 / MSVC x64 Release 配置编译通过，三项 CTest 及 GUI 离屏启动/退出检查通过。用户已反馈平台及相机大部分功能可用；本轮实际执行的投影仪只读诊断也通过。修正后的真实软件触发、GUI 完整连接与投影输出仍待复测。详细命令、结果和验证边界见 `HARDWARE_VALIDATION.md`。

首次使用时，请先在“硬件驱动”页分别点击刷新并手动连接设备。先仅打开串口检查接收区，再用小幅、短时 PAN 命令测试运动和停止；确认机械安全后再测试摇臂角度。投影先检查连接状态和 Trigger Out 2 读回，再使用单次投影。关闭应用会并行清理三个设备工作线程。设备未连接时，任何运动/投影操作都不会发出。

## 点云预览验证

2026-10-22 使用现有 VS 2022 / MSVC x64 Release 和本机 PCL 完成 GUI、单视角采集、旋转采集、在线扫描与重建程序编译。GUI 的 6 项 CTest 和重建程序的 3 项 CTest 均通过。测试覆盖参数默认值、范围、写入反馈与持久化，ASCII/二进制 PLY、RGB、中文文件名、损坏/缺字段文件、逐组全局位姿、分组选择、异步加载失败及过期请求，以及真实 OpenGL framebuffer 的彩色点和 PNG 输出。硬件验收沿用用户已反馈通过的结果，本次未重新连接硬件。

```powershell
ctest --test-dir applications/reconstruction_gui/build -C Release --output-on-failure
# 可选：保留真实 OpenGL 渲染测试截图（无需连接硬件）
applications/reconstruction_gui/build/Release/point_cloud_preview_test.exe --render `
  applications/reconstruction_gui/build/point_cloud_preview_test.png
```

## 2026-10-22 纯命令行验证

针对本轮禁止界面检查的限制，点云测试的数据模式使用 QCoreApplication，不创建窗口或访问 OpenGL；`--render` 继续保留原界面渲染测试。新增 `task_paths_test` 使用 Qt Core 验证任意名称/中文/嵌套单组目录、完整18张图像、缺图、空图、同名目录和多组歧义拒绝。CTest 将这两项及相机参数、平台协议、投影读取时序标记为 `cli`，界面控件与 OpenGL 渲染标记为 `gui`。

```powershell
cmake --build applications/reconstruction_gui/build --config Release --target ALL_BUILD --parallel 1
ctest --test-dir applications/reconstruction_gui/build -C Release -L cli --output-on-failure
ctest --test-dir applications/reconstruction_cpp/build -C Release --output-on-failure
```

本轮全目标构建通过，GUI 命令行测试 5/5、重建后端测试 3/3 通过。上次 `write fixture` 的直接错误是临时文件写入被拒绝；相同点云数据测试在受限环境外通过，本轮 CLI 测试也在受限环境外运行。没有修改系统权限或临时目录配置。

本轮没有运行 `hardware_controls_test`、`point_cloud_render_test` 或 GUI 启动检查，也没有连接硬件。控件状态、异步加载界面反馈、真实 OpenGL 输出和实机采集/投影/运动不能据此标为通过。未改变重建与 ICP 算法。

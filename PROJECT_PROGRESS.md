# 项目进度与交接记录

更新日期：2026-10-31

项目：结构光三维重建与旋转扫描系统

## 2026-10-31 Jetson GUI 同步与提交合并

用户本轮明确授权将最新 GUI 同步到 Jetson，并提交、推送、合并仓库；此前仅 Windows
试用、暂不提交的限制在本轮同步范围内解除。通过 Tailscale `100.66.244.122` 连接，
沿用既有 Jetson SSH 身份，并以原 `192.168.1.106` 主机密钥验证为同一设备。

Windows 与 Linux/aarch64 现共用“手动特征对齐”第六页，以及单视角原图保存修复：
勾选时直接采集到所选结果目录 `group_images/group_1/`，未勾选时使用任务独占临时目录
并在任务结束清理；已有图片重建只读输入且显式禁用复制。手动页保持最小点大小 1，
支持多组逐次确认、恢复工程和导出；未改变自动 ICP、结构光算法或多视角保存逻辑。

ARM64 GUI、手动对齐测试、共用临时目录/留存路径测试加入既有 CMake 构建与验证。
部署脚本新增 `deploy-gui --gui-only`：只同步 GUI、GUI 测试和图标，保留板端任务后端、
私有 Qt/Pylon/Cypress 库、插件和启动脚本；完整部署方式仍保留。新增隔离测试确认
GUI 更新不会覆盖板端原生 CUDA 或扫描后端，即使主机没有这些后端编译输出也可更新。

验证与部署已完成：

- Windows：沿用现有 VS2022/MSVC、Qt 6.5.3、PCL Release，完整 GUI 构建成功，
  CTest 10/10 通过，含多组手动对齐、单视角八种任务场景及现有网格/预览回归。
- ARM64：沿用 WSL 现有 aarch64 GCC/sysroot/Qt 6.5.3 配置，GUI 与测试交叉编译成功；
  编译保留原网格代码的有符号/无符号比较警告，未为此修改网格算法。
- 部署脚本：语法检查通过，Linux 隔离主机测试 6/6 通过。
- Jetson：八项 GUI/数据测试通过；实际 X11 `DISPLAY=:1` 会话中的手动前表面选点、
  编号标记 framebuffer、对齐预览及六页主窗口截图通过；实际 GUI `--smoke-test`
  启动/退出返回成功。Qt 有非致命的 QPainter 状态诊断，未出现启动失败。
- 使用板端已有 `applications/image_saved/1028/.../group_1_single_frame_postprocessed.ply`
  的 106255 点做人工施加已知变换回归，最大坐标恢复误差 0.0000312838 mm；不是
  实际两次扫描对应关系的精度验收。上传本地 David 点云的额外验证被自动审批拒绝，
  因此未传输该数据，改用板端已有点云完成验证。
- 部署在 `~/3drr-arm64-validation/gui`，旧 GUI 与测试备份于该目录的
  `gui-sync-20261031/backup/`。CUDA 重建后端、三个扫描后端、启动配置和全部私有
  运行库/插件部署前后 SHA256 一致；没有覆盖原生 CUDA 后端。未执行实机采集、投影
  或平台运动，也未进行实物 24 组人工对应点验收。

本次提交范围仅 GUI 源码、测试、ARM64 部署脚本及平台/进度文档。原有未跟踪的
`applications/reconstruction_cpp/reports/`、`results/` 和验证脚本保持本地，不纳入提交；
实验图片、点云、SDK 和二进制不纳入仓库。构建与测试日志、截图在 GUI 被忽略的
`build/` 下 `*20261031*` 及 `jetson-sync-20261031/`，板端验证记录在同名验证目录。

## 2026-10-30 Windows 单视角原图保存修复

按用户要求仅修改 Windows，未同步 Jetson，未暂存、提交或推送 Git；保留此前
手动特征对齐等未提交修改。多视角保存流程保持原状。

此前单视角重建没有显式传递 `--no-save-group-images`，因此后端默认复制原图；
一键采集又将原图写入 `static_objects/gui_single_*`，勾选保留时出现双份留存。
现将 Windows 单视角重建统一显式禁用后端原图复制。“已有图片重建”始终只读取
原输入，不受采集原图勾选状态影响，不额外复制原图。

“保留单视角采集原图”只控制一键单视角任务中新拍摄的原图：勾选时直接采集到
所选结果目录 `group_images/group_1/`，采集失败或重建失败时也保留该处已有图像；
不勾选时采集到本任务独占的系统 `QTemporaryDir`，成功、失败或协作停止结束后清理。
准备启动期间取消、等待设备释放超时也释放临时目录。不再在 `static_objects`
创建本次单视角采集目录。已有历史采集目录不自动清理。单独“单组结构光采集”仍
保存到其所选采集目录。

修改：`main_window.cpp/.h`、`task_paths.h`、`hardware_controls_test.cpp`、GUI README
和本进度文件。Windows 专属逻辑用条件编译隔离，没有修改结构光或配准算法。

验证：现有 MSVC/Qt/PCL Release GUI 及相关测试编译成功；Windows GUI CTest
10/10 通过。新增八种无硬件任务场景通过：勾选/未勾选分别覆盖成功、采集失败、
重建失败，以及两种勾选状态下已有图片重建。测试拦截 QProcess 启动并使用测试
进程模拟采集与重建，不运行真实硬件扫描程序。真实 `75-1` 数据的两种目录布局
离线重建均通过：外部已有原图输入不复制图片；直接位于结果目录的输入仍只有
18 张 BMP，原图 SHA256 未改变，两者点云 SHA256 均与原结果一致。
验证直接结果布局时，最初创建硬链接受环境权限限制，随后使用独立测试副本成功
完成验证。未进行相机/投影仪实机采集验收。

标准 Windows `build/Release/reconstruction_gui.exe` 已成功重新生成，包含此前
最小点大小和手动特征对齐试用功能；同目录 `reconstruction_gui_trial.exe` 已更新为
相同二进制，SHA256 一致。构建/测试日志位于 GUI `build/` 下
`*single-image-storage-20261030*`，真实数据验证位于 `single-image-storage-20261030/`。

## 2026-10-29 Windows 多组手动特征对齐试用

按用户要求先只更新 Windows，不同步 Jetson、不推送 Git；本轮也未创建提交，
修改保留在 `codex/platform-entries-and-scan-diagnostics` 工作区。异常点云研究仍暂停。

新增“手动特征对齐”页，支持一次导入 24 组或更多 PLY，以第一组或用户指定组为
固定基准，逐组对齐到已确认集合或指定的已确认组。左右双视图 Shift+左键选择同名
对应点，带编号、深度/RGB/单色着色、逐对残差、RMS 和叠加预览；至少 3 对不共线点。
显式确认后才加入集合并进入下一组，可撤销最近确认组、保存/恢复已确认进度和批量
导出。切换参考组保留共同基准坐标下的对应点，切换待对齐组则清空当前点对。
按用户后续要求移除该页“点大小”选项，参考、待对齐和叠加视图均固定为最小值 1。
该次更新时原 GUI 正在运行导致 EXE 被锁，未终止用户程序；使用同一 MSVC 配置
成功生成同目录 `build/Release/reconstruction_gui_trial.exe` 供切换试用，原 EXE 尚未
替换。更新后 Windows CTest 10/10 通过，仍未同步 Jetson 或提交、推送 Git。

手动求解使用独立的 SVD 刚性变换，列向量 `p_base = R * p_source + t`，不缩放、
不追加 ICP；原始每组坐标和颜色保留，变换绝对映射到基准坐标系并只应用一次。
重复、缺失和近共线点对会报错，反射不会作为旋转接受。该页面不接入自动扫描与原
ICP 求解流程。规则物体的对称角对应须由用户辨认，低点对残差不保证角点身份正确。

工程 JSON 记录输入路径、SHA256、确认顺序、对应点与变换；恢复时校验文件及重新
求解矩阵，失败保留现有工作区。**未确认点对不保存**。导出新建独立结果目录，包含
逐组已对齐 XYZ/RGB PLY、全部已确认点直接叠加的 `manual_merged.ply` 和工程 JSON，
不做降采样或网格化，原始文件不变。可将合并文件继续送入“网格化&填充”页。

实际改动：GUI 的 `manual_alignment.{h,cpp}`、`manual_alignment_page.{h,cpp}`、
`manual_alignment_test.cpp`，以及现有 `point_cloud_viewer.{h,cpp}`、`main_window.cpp`、
`hardware_controls_test.cpp`、`CMakeLists.txt`、GUI README 和本进度文件。

验证：现有 MSVC/Qt/PCL Release 构建成功；Windows GUI CTest 最终 10/10 通过，
覆盖 24 组立方体已知姿态、坐标方向/非重复应用、退化/反射、撤销/恢复/输入变化校验、
完整导出和真实 OpenGL 前表面选点/标记绘制，原有预览/网格化/硬件界面回归通过。
现有 David 第 003 组 96160 点在人工施加已知变换的离线回归中，完整坐标恢复最大
误差 0.0000316873 mm，导出点数一致；这不是实际两次扫描之间的对应关系精度验证。
原生界面截图已检查；未做实物立方体 24 组人工选点验收，未访问硬件或 Jetson。
最终日志和截图位于 GUI 被忽略的 `build/`，未暂存任何文件。

## 2026-10-28 粗配准逐组导出与“网格化&填充”页面

用户确认逐组文件应为“旋转台初始粗配准后、ICP 之前”，并要求 Windows/Jetson
双端同步后提交、合并仓库。异常点云研究按用户要求暂停，本轮不修改其滤波规则。

“保存多视角后处理点云”更名为“保存多视角粗配准点云”。GUI 使用新增
`--save-coarse-pointclouds`，并明确禁用旧相机局部点云导出；Windows/Linux 在线
扫描启动器均转发该选项。输出 `group_pointclouds/group_NNN_coarse_aligned.ply`
及同名 JSON，记录锚点、mm 单位与 `localToCoarsePose`。旋转为源组名义 PAN/俯仰
姿态到锚点姿态的行矩阵变换，平移按现有 ICP 初始质心规则直接计算到第一有效组。
不应用 ICP、相邻位姿累积或全局优化。原局部点云仍在内部供配准和融合使用；
在线临时缓存照旧清理。旧命令行局部导出与单视角输出保留。

点云预览识别 `scan_run.json` 的 `coarseFile`，标注“粗配准”，不重复应用最终
globalPose；因此即使关闭配准诊断，仍可查看已保存的粗配准组。

新增第五页“网格化&填充”，支持选择当前融合结果或外部 PLY，在后台采样、估计
法线并生成网格。默认采样 0.30 mm、法线邻居 20；采样后最多处理 750000 点。
默认封闭方式保留最大连通主体、沿近邻传播统一法线，使用精细度 8 的 PCL Poisson
重建缺测表面，并合并生成网格中的亚微米重复顶点接缝。局部方式仍提供最大边长
1.50 mm 的贪婪三角化。默认开启小孔填充，边界中心最大半径
2.00 mm，只对不超过 256 顶点、方向一致、近似平面的简单闭合边界进行局部投影
与耳切三角化，局部方式下保留较大、复杂及明显非平面的开口。用户随后明确要求填上
载物台接触面的大开口，因此新增默认开启的“底部填充”：闭合方式下沿可选 X/Y/Z
正负方向裁切并封成平面，不受小孔半径限制，封底环最多 16384 顶点。默认方向为相机
Y 正向、内缩 1.00 mm；不改变原始点云。无法可靠封闭时明确报错。状态分别显示小孔、
底部新增面数及剩余边界边，可旋转/平移/缩放预览，导出完整二进制 PLY 或 ASCII
STL；输出采用独立文件与原子写入。界面名称的 & 已按 Qt 助记符规则转义。

实际验证：

- Windows：沿用 VS2022/MSVC Release，GUI 与在线扫描启动器构建通过；GUI CTest
  8/8、重建 CTest 3/3 通过。新增回归覆盖已知粗配准方向、非单位锚点、局部坐标不变、
  粗配准预览不重复变换、后台网格页面状态、小孔尺寸限制、任意平面填充、强非平面
  孔洞保留、三角面绕序及 PLY/STL 导出；真实 OpenGL 面渲染与页面截图通过。
- 真实 David 前三组：常规 full-scan 和 pipeline-existing 在线重放均为 3/3 注册，
  粗配准文件逐点符合侧车矩阵，最大 float32 导出误差约 0.0000153 mm，点数保留。
  原始版本与新导出版本最终融合均为 120092 点，完整 PLY SHA256 同为
  `a8527a1f13831d85e29eea4662fc2f60e1d3df777cf499b353e5ea7efd1a6dcd`。
  GUI 导出仅有 coarse_aligned 文件，在线局部缓存已清理。
- 完整 David 融合点云 506041 点：局部方式对照生成 334750 个三角面、小孔新增
  722 面；最终默认封闭方式在 Windows 生成 106329 顶点、212658 面，底部新增
  385 面，剩余边界边为 0。独立读取导出 PLY 确认全部 318987 条边均由两个面共享，
  封底面共面。单元测试还覆盖 300 边圆柱截面、超过 256 点的大底部环、正负轴向裁切。
  最终 Windows 页面截图已检查，“底部填充”名称正确，操作按钮保持可见。
- ARM64：既有 WSL 工具链构建 GUI、七个测试及 online_scan 通过；部署脚本
  语法检查和主机部署回归 5/5 通过。板端七项 GUI/数据测试均通过。
- Jetson：沿用原 CUDA 原生构建配置（架构 87），后端 CTest 4/4 通过；显式 CUDA
  相位差分测试最大相位误差 0 rad。板端也完成原版本/新版粗配准开关的实际点云
  融合字节一致性、侧车 JSON/矩阵/点数检查。最终在板端使用同一份完整 506041 点
  David 点云验证底部填充：106323 顶点、212646 面、底部新增 385 面、0 条边界边；
  独立检查每条边均由两个面共享。两端各用现有 PCL，网格计数的小差异不作为位姿或
  原始重建差异。新页面在实际 X11/OpenGL 会话通过截图验收；该板当前 DISPLAY=:1，
  使用当前 GDM 会话认证。最初假设 :0 的窗口启动失败，改用实查会话后通过。

已将 Windows 运行目录及 Jetson 当前 GUI、原生 CUDA 重建后端、online_scan 与测试
同步。板端旧二进制备份在
`~/3drr-arm64-validation/gui/mesh-coarse-20261028/original-runtime/`，验证和部署
日志、校验清单在同级目录。加入底部填充前的中间版本另备份在 `before-bottom/`。
最终板端 GUI SHA256 为
`c45e0032f0d4fced11a6e57ff4f31099e818e2ff60940b51361aa21d272be746`，
CUDA 后端为 `f6ccfd8c4f635a33bb4d64f45a8276f563977b76efe0c03a15d212764c058355`。
私有 Pylon 运行库、标定、udev 规则、原有输入和扫描输出没有覆盖；运行中的旧 GUI
需重启原启动器加载新页面。网格生成使用 CPU PCL，相位 CUDA 加速仍保留。

本轮未运行新的实机采集、投影或平台运动；online_scan 仅做参数接受检查，实际并发
重建链路用已有图像离线重放验证。数据、网格、截图、二进制和日志均留在忽略目录，
不进入 Git。Git 提交、推送与用户明确授权的 main 合并结果以本轮最终报告为准。

## 2026-10-28 单视角相位、深度与有效掩膜导出开关

在 GUI“数据导出配置”第一行右侧新增“保留单视角相位、深度和有效掩膜”，默认关闭，
与采集原图保留和多视角地图导出独立。现有三行两列布局不变，新控件使用通用 QSettings
保存/加载。对“已有图像重建”和“单视角采集与重建”的重建阶段传入已有
`--save-group-maps` / `--no-save-group-maps`；只采集图像的任务不会生成深度地图。

勾选后保存到用户所选结果目录 `group_maps/<组名>/`：
`absolute_phase_raw16.png`（相位 rad×100）、`depth_raw16.png`（相机 Z 深度 mm×100）
及 `valid_mask.png`（0/255 深度有效掩膜）。沿用后端已有 PNG 导出实现，关闭时不生成
本次地图、不清理旧结果；不改动相位解码、单视角模式的滤波设置、ICP 或融合算法。

修改范围为 `applications/reconstruction_gui/main_window.{ui,cpp}`、
`hardware_controls_test.cpp`、GUI `README.md` 和本进度文件。控件回归检查新选项的文字、
位置、默认关闭、开启/关闭持久化，以及不联动原图与多视角选项。

实际验证与同步：

- Windows：既有 VS2022/MSVC Release 构建通过，GUI CTest 7/7 通过，实际窗口截图
  确认新选项显示完整。以本地 david24 第 003 组离线运行单视角保存开/关对照，
  均为 101,297 点，PLY SHA-256 均为
  `3c7ff24d99627ec4c7a6a0a8d95e2bce07de05e5c16a26d03b62029c33e38dae`。
- ARM64：既有 WSL 交叉配置构建 GUI 和测试通过；Jetson 六项测试与实际 X11 布局检查通过。
- Jetson：用板端现有 `static_objects/david` 原图和当前 CUDA 后端离线运行单视角保存
  开/关对照，均为 133,298 点，PLY SHA-256 均为
  `3d06d851f7dcf82aaa2c457ae25c4d76dc55921cf27213ce2431a753d9c5949e`。
  两端使用各自已有输入，不把点数差异当作平台误差。已独立读取两端导出的 PNG，
  验证 4096×3000 尺寸、相位非零像素数、深度与有效掩膜一致，以及关闭时不创建地图目录。
- 仅更新板端 GUI 和测试程序，备份位于
  `~/3drr-arm64-validation/gui/backups/single-view-maps-20261028-193537/`。
  GUI 新 SHA-256 为 `9e4521af6617d54c2cacf0401ce61ed9da1c95fdb4bfb4702d00e77290f0fb13`；
  CUDA 后端仍为 `4009a85cba3fc55e491532e3da56c9970c729be645c041adf43d0575e0df4086`。
  保留刚恢复的 Pylon 私有运行库和相机 USB 规则。重启原 `run-gui.sh` 即加载新界面。

本轮未运行新的真实相机采集、投影或平台运动；一键采集重建复用同一个单视角参数构造
路径，实机采集链路未重新验收。日志、截图和导出对照位于本地忽略目录
`applications/reconstruction_gui/build/single-view-maps/`，板端证据在 GUI 下
`single-view-maps-20261028-193537/`；原图、点云、地图和二进制均不进入 Git。

## 2026-10-28 Jetson 卸载 Pylon 后的 GUI 运行库恢复

用户反馈删除 pylonviewer 后 GUI 无法启动，通过 WSL SSH 加 HostName 覆盖连接
`192.168.1.106` 排查。板端 apt 历史确认执行了 `apt purge pylon`，卸载的是完整
`pylon 26.06.2-deb0`，随后 `apt autoremove -y` 又移除了 OpenCV 4.5.4 组件；
OpenCV 在本轮之前已由用户重新安装。`/opt/pylon` 已不存在，GUI 私有 Qt/Cypress
库仍完整；在实际启动器的库路径下，缺少的是 Pylon/GenICam 运行库。

采用不需要 sudo 的应用私有运行库恢复，没有重新安装 viewer、修改系统包或更换版本：

- 从现有交叉 sysroot 恢复同版本 Pylon base/utility 12.2.0 及 GenICam 核心库到
  `~/3drr-arm64-validation/gui/lib/`，保留原符号链接；拒绝覆盖内容不同的已有文件。
- 静态 `ldd` 通过后，实际初始化仍暴露缺失的动态日志模块，不能仅凭 ldd 宣称修好。
  从板端保留的 `~/Downloads/pylon-26.06.2_linux-aarch64_debs.tar.gz` 提取原版包，
  仅恢复 `liblog4cpp_gcc_v3_5_Basler_pylon_v1.so`、`libpylon_TL_usb.so`、
  `libuxapi.so.15.1.0` 及其符号链接、`pylon-libusb-1.0.27.so` 到 GUI 私有 lib。
  没有复制 vendor Qt、viewer 程序、AI 组件或完整 SDK 到项目仓库。
- 原 `run-gui.sh` 已优先搜索该 lib，未修改启动脚本、GUI 二进制、任务后端或标定。
  从 GUI 启动的子任务继续继承该运行库搜索路径。

实际验证：GUI 与四个后端的动态依赖均无缺失；六项现有 GUI 测试全部通过；实际
X11 会话下的点云 OpenGL 测试通过，检测到 300 个彩色 framebuffer 像素。
临时 ARM64 只读探针通过 Pylon 初始化和 `BaslerUsb` 传输模块枚举。
实际 `run-gui.sh` 启动后窗口 `IsViewable`，已截取本软件窗口并保留 GUI 运行给用户使用。
首次启动验证时 USB 列表没有 Basler 相机或投影仪，枚举设备数为 0。

用户随后接入相机，`lsusb` 已识别 `2676:ba02`，但原 Basler 规则随包被删除，
`/dev/bus/usb/002/007` 为 root:root、0664，无当前用户 ACL，Pylon 仍枚举 0 台。
准备并上传 `~/3drr-arm64-validation/gui/install-camera-usb-rule.sh`，只匹配 Basler
USB 厂商 `2676`、设置 group=plugdev / mode=0660 / uaccess；不覆盖内容不同的同名规则。
SSH 非交互 sudo 需要密码，用户已在板端执行脚本并反馈成功。随后 SSH 实查确认
`/etc/udev/rules.d/70-3drr-basler-usb.rules` 生效，设备为 root:plugdev，并有
`user:timthereis:rw-` ACL。Pylon 成功枚举 1 台 `BaslerUsb` 相机，序列号 `40129339`。
GUI 点击“刷新”即可重新列出设备；本轮未通过 GUI 打开相机或启动采集、投影和运动。

恢复前后 GUI SHA-256 均为
`1fc380d90e8b01f6d92d35b5acd11dd5babf5fcbe8859ee70f0de71e41fc1384`；
CUDA 重建后端 SHA-256 均为
`4009a85cba3fc55e491532e3da56c9970c729be645c041adf43d0575e0df4086`。
未重新构建应用，只交叉编译了本地临时诊断探针。

板端证据保留在 `~/3drr-arm64-validation/gui/pylon-runtime-20261028-174832/`，
包含安装包清单、依赖/自测日志、恢复来源、探针、GUI 启动记录和窗口截图。
本地临时脚本与截图在忽略目录 `applications/reconstruction_gui/build/jetson-runtime-repair/`。
本轮 Git 仅更新本进度文件，运行库、安装包、编译产物和截图不提交；之前保留的
实验数据/未跟踪脚本均保持原样。最终提交与推送结果以本轮 Git 输出为准。

## 2026-10-27 新 david24 第 003 组眼区复查与 main 同步

用户提供新的 `applications/image_saved/rotary_objects/david24/` 原图及
`results/current/david24/group_pointclouds/group_003_postprocessed_local.ply`，
随后明确只分析第 003 组眼睛。旧 `david_18views` 的原图对应关系不再作为本次依据。
在新目录离线重放后得到 96,160 点，完整 PLY SHA-256 与用户文件一致：
`93834ba5cb2c21b3a5b41d0b84051f1306b4d2d38848d30074551e2a48fe42bb`。

眼区原相机 0 基 ROI `[1970,1205,2075,1270)` 共 6,825 有效像素；同一眼区与
第 001/002 组重投影共有 6,817 像素，其中 144 像素相对两组均靠前超过 0.5 mm。
示例 `(2029,1235)` 的相机 Z 分别为 383.692、384.669、384.910 mm，前凸差约
0.98/1.22 mm。候选 Gray 余量最低约 0.315，无标定外推，8 个标定样本的拟合 RMSE
中位数约 0.105 mm；没有把这些候选当作几何真值或删点掩膜。
证据优先支持检查局部相位测量偏差，而不是直接改 ICP 或认定整周错码。
完整指标、方法、限制与局部置信融合/重拍对照方案见
`applications/reconstruction_cpp/SCAN_QUALITY.md` 第 6 节。

诊断图和摘要保留在忽略目录 `applications/reconstruction_gui/build/david24-analysis/`。
本轮未改动算法、原图、已有点云、标定或板端程序，也未做新硬件扫描；只维护两份文档。
已有 ROI 数值/输入保护测试 1/1 通过；第 001/002/003 组重放 PLY 均与原文件哈希一致，
原始点投影回自身有效像素的最大误差约 0.000165 像素。本轮没有重新编译程序。

用户询问仓库首页缺少更新后，已说明此前推送目标为
`codex/platform-entries-and-scan-diagnostics`。随后用户明确要求“直接提交合并”，
已将 GitHub `main` 从 `0be4b6f` 非强制快进到已验证的 `96e0ffe`，并通过 Git fetch
核对远程结果；平台入口、CUDA 和内置点云页现已能从 main 浏览。
本轮新分析文档的最终提交/同步结果以最终 Git 输出为准。

## 2026-10-27 内置点云预览页

主窗口新增第四个“点云预览”标签页，复用现有 PCL 异步加载和 Qt OpenGL 组件。
页内“打开 PLY…”、路径框回车、文件菜单、逐组“查看”和重建成功预览共用此页。
支持 ASCII/二进制 PLY、旋转/平移/缩放、重置视角、坐标轴、颜色与点大小、截图；
可用的逐组 PLY 与位姿仍按原报告加载。页签切换保留点云，实时刷新只更新数据、
不抢回页签，嵌入模式隐藏关闭按钮并忽略 Escape 的对话框关闭行为。
没有改动重建、ICP、融合、坐标变换或渲染算法。

修改文件：`applications/reconstruction_gui/main_window.cpp`、
`point_cloud_preview.{h,cpp}`、`hardware_controls_test.cpp`、GUI `README.md`
和本进度文件。回归覆盖第四页嵌入、打开后切页、手动输入路径并按回车、异步加载、错误清空、连续请求
取最新文件、后台刷新保留当前页及再次进入保留点云；保留原独立预览渲染测试。
异步测试安排在既有设备状态测试之后，避免事件循环提前处理启动枚举的 busy 信号，
导致原有“设备未连接时保存曝光”检查出现时序干扰。

实际验证：

- Windows：沿用现有 VS2022/MSVC x64 Release、Qt 6.5.3、PCL，单进程构建通过，
  GUI CTest 7/7 通过；使用历史 David 融合结果在主窗口实际显示并保存截图，
  当前融合组显示 534,936 点，其余可用组按原报告加载。
- ARM64：沿用 WSL 现有 GCC/sysroot/Qt 交叉工具链，GUI 和六个测试程序构建通过。
- Jetson：六项测试全部通过；在已有 X11 图形会话中，原独立预览和新嵌入页的
  OpenGL 实际渲染均通过。新页加载 `once_rotary/rotary_icp_merged.ply` 的 532,582 点。
  测试没有执行采集、投影或旋转运动，本轮不代表新的硬件扫描验收。

已仅更新 Jetson `~/3drr-arm64-validation/gui/` 下 GUI 与测试二进制；旧版备份在
`backups/preview-page-20261027-173928/`。用户重启原 `run-gui.sh` 即可看到新页。
更新后 GUI SHA-256 为 `1fc380d90e8b01f6d92d35b5acd11dd5babf5fcbe8859ee70f0de71e41fc1384`。
CUDA 重建后端未替换，更新前后 SHA-256 均为
`4009a85cba3fc55e491532e3da56c9970c729be645c041adf43d0575e0df4086`。
没有上传 SDK、点云、原图、标定或编译产物到 Git。

本地测试日志与两端截图位于忽略目录
`applications/reconstruction_gui/build/preview-page/`；ARM64 构建日志为 WSL
`/tmp/3drr-preview-page-build.log`，板端测试日志与截图位于 GUI 目录下
`preview-page-20261027-174219/`。本地临时部署脚本只替换 GUI，避免调用
整包部署脚本覆盖 CUDA 后端。

## 2026-10-27 平台入口、交叉编译笔记与扫描质量核查

用户确认采用两个平台入口、共用核心源码的布局。新增 `Windows/{README.md,build.ps1}`
和 `Linux-aarch64/{README.md,run.sh}`，根 README 增加平台导航；`applications/`、
`drivers/`、`cmake/` 保持共用。底层 `3Drr-linux-arm64/` 工具链和 SDK 路径保留以兼容
既有 CMakeCache，没有搬动/删除原构建目录、SDK、标定或实验数据。Linux 入口按白名单
委托现有脚本、保留参数与退出码；Windows 入口复用既有配置和单进程构建，只有已注册
CTest 的模块才运行测试。首次 GUI 配置可通过新增的 `THREEDRR_QT_HOST_ROOT` 明确指定
同版本 x86-64 Qt 主机工具。
根 `.gitattributes` 固定 Bash/udev 文件为 LF，避免 Windows 的 autocrlf 令新 Linux
入口在重新检出后无法执行。

根目录新增 `交叉编译学习笔记.md`，说明 Windows 原生、WSL→AArch64 交叉、Jetson
原生/CUDA 三种构建的区别；按实际 GCC 11.4、sysroot、Qt 主机/目标库、Cypress/Pylon
依赖、ELF 检查、部署布局和运行验证整理命令。明确 Qt staging 是前置准备，普通 CPU
交叉部署可能覆盖板端 CUDA 后端，未声称已完成 CUDA 的 WSL 交叉工具链。

新增 `applications/reconstruction_cpp/SCAN_QUALITY.md`：球体朝向的几何不可观测性、
立方体离散对称分支与单平面退化，建议实测转台/双轴标定、非对称刚性夹具、受约束
微调和可观测性验收；没有宣称更换 GICP/特征算法即可消除对称性。本轮未修改 ICP、
源/目标设置、位姿累积、融合或质量阈值。

用当前 Windows 后端离线重建历史 David 第 003 组：76,420 点 PLY 与用户指定旧文件
SHA-256 相同（`b7728376fc53d9430ca1448fef4bdbc2e5410a38bf9fb3d534cdfd8536b899e3`）。
候选眼区为原相机 0 基 `[2040,1220,2160,1300)`；不是屏幕红框的精确错误真值。
9600 相位有效/9596 深度有效像素，解包裹整数周期索引均为 20，无存活饱和像素；
调制度中位数 0.6985、闭合误差中位数 0.01332，均通过当前门限；局部深度敏感度约
`-3.266 mm/rad`，假设 ±2π 分别约造成 -19.66/+21.37 mm 深度变化。
这些证据支持继续检查细微相位偏差/照明等因素，不构成已确定光学根因或已修复眼部的结论。

读取既有 18 组报告重新核查：每组融合保留/排除点与局部点云分区一致，行向量位姿组合
最大误差约 `1.14e-13`；1,904,866 输入点独立体素融合为 534,936 点，与原最终 PLY
逐点误差为 0。候选眼区 2027 个后处理点对其他 17 组的最近距离中位数约 0.090 mm、
P95 约 0.300 mm，30 点超过 0.5 mm；近邻一致性仍不是形状真值。新工具
`inspect_phase_roi.py` 只读原图、float32 相位/深度和项目 HDF5 标定，输出质量图、
标定敏感度及整周误差假设；输出必须是新目录，未对源点云自动删点/抹平。

本轮实际检查：Windows 重建/GUI/static_scan/rotary_scan/online_scan 构建通过，
重建 CTest 3/3、GUI CTest 7/7 通过；扫描项目未注册 CTest，明确只做构建。
WSL GCC ARM64 重建、GUI/六项测试目标、三种扫描程序交叉构建与架构检查通过；
显式 Qt 主机工具路径配置通过。Linux 平台分发测试 4/4、部署布局回归 5/5、
Cypress 生命周期桩测试、ROI 已知二次模型/导数/±2π/输入不变性测试均通过。
早期测试中的 Windows 临时目录权限问题已通过把测试临时目录限定到忽略的 build 内解决；
Cypress 测试改用项目实际 GNU C99 方言暴露 POSIX 声明，没有改编译器、SDK 或驱动功能。
本轮未做新硬件扫描、烧写新条纹或重标定，也未部署 CPU 程序覆盖已有 Jetson CUDA 后端。

按用户“把代码推送到仓库”的要求，将此前保留的已验证 Linux/Pylon 兼容、Cypress
生命周期、ttyUSB1 默认及实时预览维护源码一并纳入审查范围；适配器源只清理行尾空格，
原注释与许可证保留。SDK 及其受限头文件/二进制不上传，本地 SDK 边界已补充到文档；
旧实验报告、MATLAB 对照实验工具、原图、点云与编译输出继续保留本地。
新代码和文档的清单以本轮提交为准，本地复查证据位于
`applications/reconstruction_gui/build/platform-and-quality/`，不提交原始实验产物。

同步目标为开发分支 `codex/platform-entries-and-scan-diagnostics`，不直接推送或合并 main。
原 SSH 22 端口读取被关闭，已用相同 GitHub 仓库的 HTTPS 成功 fetch 并完成推送预检，
未修改永久远程 URL、凭据或强制改写历史；实际提交/推送结果以最终 Git 输出为准。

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

Windows 侧的采集、重建、配准、融合和 GUI 工作流已有较完整的构建与离线数据验证。WSL2 到 Jetson Orin NX 的 ARM64 交叉编译、部署和无硬件自测也已有成功记录。Jetson GUI 主窗口与相机预览已有用户运行日志反馈；最新修复后，投影仪桥连接和 I²C 只读回读已实测通过，用户确认新版 GUI 投影仪连接正常、相机默认关闭触发、旋转台默认串口为 ttyUSB1。当前仍不能视为完整硬件移植验收：平台反馈与运动、相机同步采集和实时扫描尚需整机验证。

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

## 2026-10-26 硬件反馈修复（19:38 日志之后）

用户提供最新 Jetson 地址 `192.168.1.106`，通过现有 SSH 身份加 HostName 覆盖成功连接；没有修改或上传 SSH 密钥，也没有自动修改本机 SSH 配置。原 `jetson` 别名仍可能指向旧地址，后续执行脚本前需核对。

本轮改动：

- `applications/reconstruction_gui/main_window.cpp`：启动加载旧设置后将触发模式设为关闭，避免上次保存的开启状态覆盖启动默认值；Linux 初始串口改为 ttyUSB1，枚举刷新保留手动选择，原选项消失时优先选择 ttyUSB1。启动不自动连接或移动设备。
- `applications/rotary_scan/main.cpp`、`online_scan_linux.cpp`：Linux 命令行默认端口统一为 `/dev/ttyUSB1`，Windows 仍为 COM3。
- `drivers/DLP3010Ctrl/src/cypress_i2c.c`：补齐非 Windows 平台的 `CyLibraryInit` / `CyLibraryExit` 生命周期，覆盖枚举、打开、配置失败后的清理与重连；权限错误追加 udev 提示。保留原 Windows DLL ABI 适配。
- `applications/reconstruction_gui/hardware_controls_test.cpp`：回归旧设置保存触发开启时的启动默认值，以及 Linux 串口枚举、手动选择和重新出现时的首选行为。
- `3Drr-linux-arm64/tests/host/cypress_i2c_lifecycle_test.c`：使用实际适配器与 SDK 桩验证初始化顺序、各阶段失败清理、重复连接/断开及错误消息保留，不访问 USB。
- `3Drr-linux-arm64/deploy/udev/70-3drr-projector-usb.rules`、`scripts/install-projector-usb-rule.sh` 和根 `.gitignore`：提供并允许跟踪仅匹配 `04b4:000a` 的投影仪访问规则。安装脚本不覆盖已有不同内容的同名规则，只针对匹配设备触发权限更新。

投影仪问题分为两个已经确认的原因：

1. Linux SDK 的 `CyGetListofDevices` 在库未初始化时返回 `CY_ERROR_REQUEST_FAILED=6`，当前适配器此前缺少初始化调用。修复后板端探测不再出现此错误。
2. 板端 USB 节点原为 root:root、0664，SSH/GUI 用户无法写入，后续 `CyGetDeviceInfo` 返回 `CY_ERROR_ACCESS_DENIED=1`。用户已在 Jetson 终端执行提供的安装脚本；复查节点为 root:plugdev、0660 加 ACL，现有用户属于 plugdev，桥接连接/释放通过。

实际验证与部署：

- Windows GUI、旋转采集和在线扫描 Release 构建通过；GUI CTest 7/7 通过，包含新增的启动默认值回归。
- ARM64 GUI、六个 GUI 测试程序、static_scan、rotary_scan、online_scan 构建与架构核验通过；已更新部署到 `~/3drr-arm64-validation/gui/`，包含上一轮补齐的后端目录布局。
- 板端 GUI 六项无硬件测试通过，GUI、平台插件和四个任务后端动态依赖检查通过。Qt offscreen 测试有绘制/尺寸提示，不属于真实窗口渲染验收。
- WSL 原生 GCC 编译实际 `cypress_i2c.c` 与新生命周期测试，回归通过。
- 真实投影仪桥连接与释放通过。
- 真实板端 `static_scan --diagnose-i2c` 通过：GPIO6 总线授权成功，五组读取时序均 PASS；控制器 ID 连续回读为 `0x0B`，OperatingMode 为 `0x02`，RGB LED IDAC 寄存器为 700/700/700（不是 mA），最终 `anyPassed=1 busReleased=1`。没有启动投影、写入 LED 电流或发送旋转台运动命令。

本轮 Windows 日志：GUI/旋转采集 `build/build-hardware-fix-20261026.log`、GUI `build/ctest-hardware-fix-20261026.log`。WSL 日志：`/tmp/3drr-{gui,scanners,target}-hardware-fix-20261026.log` 与 `/tmp/3drr-projector-readonly-20261026.log`。桥接探测的小程序和操作脚本只保留在忽略的 `3Drr-linux-arm64/build/`；编译产物、日志均不提交。

新版部署后，用户已退出旧 GUI 并重启，确认“触发默认关闭、串口默认 ttyUSB1、投影仪连接”三个项目均正常。因此新版 GUI 的默认值和完整投影仪连接已有用户实机确认；实际投影、相机同步采集、平台接收/运动与整机扫描仍未验证。

本轮暂不自动提交：修改涉及进入任务前已有的未提交源码，尤其 `cypress_i2c.c` 本身受全局忽略且没有 Git 基线，无法只通过 Git 暂存本轮增量而不混入既有本地内容。依照 AGENTS.md 保留所有本地修改，不将其整体加入自动提交。本轮无新 commit；当前分支 main，未推送 GitHub。前一轮部署修复提交为 `1674400`。

## Jetson 硬件现状与未解决问题

用户此前提供的 `lsusb` 输出包含：Basler 相机 `2676:ba02`、Cypress DLP3010EVM-LC `04b4:000a`、两个 CP210x USB-UART `10c4:ea60`。最新日志显示相机 40129339 已连接并启动预览；用户确认 ttyUSB1 为旋转台串口。投影仪此前的 SDK 初始化与 USB 权限问题已按上节修复，桥连接及 I²C 只读事务已实测通过；不能将此等同于实际投影与同步采集验收。

尚未确定的问题：

- DLP I²C：最新 Linux 桥连接与只读回读通过，新版 GUI 完整连接也已由用户确认。下一步验证实际投影与相机同步，不再将原 status=6 当作物理 I²C 故障。
- 串口：用户已确认 ttyUSB1，但尚未验证接收数据与真实运动。后续核对波特率、USART 模式、协议和 TX/RX 接线；打开串口成功不等于平台协议验收。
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

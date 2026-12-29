# 项目进度与交接记录

更新日期：2026-12-29

项目：结构光三维重建与旋转扫描系统

## 2026-12-26 Android 扫描伴侣 v0.4 点云与模型查看器升级（已合并至 codex 分支）

按用户要求聚焦移动端 `applications/mobile_companion/` 的点云与三维模型查看/检验体验，未改动 Jetson 发布服务（`service/`）、本地 AI 助手（`AiAssistant*`）、主机进度（`HostProgress*`）、通信协议版本或 C++ 重建/ICP 核心代码。本轮通过 PR #2（合并提交 `4234b8f`，含 `2780a2e`、`3584290`、`ef30a89`）合入 `codex/platform-entries-and-scan-diagnostics`。

核心改动（`versionCode = 10`，`versionName = "0.4"`）：

- OpenGL ES 3.0 渲染与着色器（`ModelSurface.kt`、`ViewerShaders.kt`）：升级 GPU VBO/IBO 硬件缓冲与 EGL 上下文恢复；新增离屏深度纹理 EDL（Eye-Dome Lighting）轮廓阴影（带兼容回退）、点大小调节（1.0~8.0 px）、5 种着色模式（原始颜色、Y/Z 高度、无紫科学伪彩 Turbo、单色），以及网格实体+线框叠加与 `fwidth` 抗锯齿光学斑马纹（Zebra Stripes）。
- 端侧几何体检与精准拾取（`ModelAnalysis.kt`、`ModelPicking.kt`）：纯 Kotlin 实现网格水密性与破洞分析（兼容索引 PLY 与非索引 STL 的 0.0005 mm 顶点焊接、破洞环数、开放边界/非流形边 3D 高亮、表面积 cm²、闭合体积 cm³ 与预计 PLA 克重 1.24 g/cm³），以及统一毫米坐标系的点云前景优先拾取与网格双面 Möller–Trumbore 射线-三角形求交（均支持剖面过滤）。
- 移动端交互与工具箱（`ViewerActivity.kt`、`ViewerSheet.kt`、`ViewerOverlayView.kt`）：底部新增“工具”入口与单活悬浮工具条，支持长按上方 112 dp 防遮挡 2.5× 放大镜准星三维 mm 测距（标签随截图保留）、X/Y/Z 实时片元剖切、异步 3D 打印体检报告卡片与双模型同毫米坐标系 A/B 叠加对比。
- Linux 构建与自动预发布：`applications/mobile_companion/scripts/build-linux.sh`、`scripts/generate_test_models.py` 及 `.github/workflows/mobile-companion-apk.yml`、`.github/workflows/mobile-test-models.yml`；已自动发布 GitHub Pre-Release `mobile-v0.4-debug`（含 `ScanCompanion-Android-v0.4-debug.apk` 及 5 份毫米级 PLY/STL 测试模型）。

验证与边界：

- `./scripts/build-linux.sh testDebugUnitTest lintDebug assembleDebug` 与 GitHub Actions 流水线全部通过：JVM 单元测试 31/31 通过（含新增 `ModelAnalysisTest` 7/7、`ModelPickingTest` 8/8），Android Lint 0 错误，生成 `app-debug.apk`（未提交至 Git 源码树）。
- 用户已在红米 K70 真机下载预发布版 APK 与 5 个测试模型完成实际体验并反馈效果良好；尚未在 Android 模拟器/真机上重跑 `connectedAndroidTest` 仪器测试，也未重测本轮 APK 与 Jetson 局域网扫码联调（云端/Actions 构建为临时调试签名，如需无损覆盖原电脑旧版保留本地模型与配对，需在原电脑拉取分支执行 `scripts/build.ps1`）。

后续交接待办（供新对话接棒）：

- 若继续打磨 `ScanCompanion` 移动端：可按用户反馈微调真机手感，或扩展端侧去噪/简化、多段角度测量、导出带物理标尺截图、或后续再评估 Jetson/AI 联动。
- 若继续推进主机/扫描端或合并主线：仍以 `codex/platform-entries-and-scan-diagnostics` 为当前最新开发分支，严格遵守 `AGENTS.md`（不自动推送 `main`、不擅改 ICP 默认行为）。

## 2026-11-16 Pi-Apps移除与STL AI编辑可行性（清理完成，未立项）

按用户要求移除Pi-Apps主程序、菜单/桌面/自启和root命令入口，先备份，不连带卸载其他应用/依赖；root入口由用户本地sudo授权后实际删除。Bambu主程序摘要/入口保持，扫描系统370个保护文件复核不变。备份~/3drr-arm64-validation/pi_apps_removed_20261116/pi-apps-backup.tar.gz。

用户希望本地模型调用工具编辑STL，模型大小不限，希望覆盖常规几何、打孔文字拼接与自由造型。实测Orin NX16GB/8核、JetPack6.2.1、空闲可用约13GiB。仅做资料和现有几何代码评估，未部署/下载模型或开发编辑功能。常规和中等几何编辑可走受约束工具调用，自由造型涉及语义选区/变形/拓扑，不能靠更大语言模型保证。评估、内存/工期规划及边界见applications/reconstruction_gui/LOCAL_STL_AI_FEASIBILITY_20261116.md，均非实测推理结果或交付承诺；等待用户决定是否做。

## 2026-11-16 Jetson正式同步GUI、安装Bambu Studio（完成）

用户开机后要求同步。已严格验证既有SSH身份连192.168.1.109，确认空闲、备份、候选检查后正式部署11/16包，原桌面入口保留，手机重建进度与网络恢复修复已上板，独立服务代码同步。正式GUI SHA dc66d6a928bfd011426dcf7eabe7c713891a1b9f941c50b6fc8ff2497bf6b77f，候选与正式相同。370个保护文件内容/权限完全保持，native CUDA、采集后端、标定、库、GUI设置、真实配对与模型不变。候选及正式12项离线、network-smoke换IP/恢复/新QR/身份模型Native设置保持、候选Python19项、X11 GUI检查及截图检查通过。没有真实采集/投影/转台/打印，K70真实Wi-Fi联调未做。

Bambu Studio Flathub 2.9.1 aarch64已在用户目录完成安装，不使用sudo、不升级系统库/CUDA；主程序ELF为AArch64，内含204个H2S命名JSON资源，中文配置向导实际打开并取图检查，桌面入口Bambu Studio。用户级Flatpak Portal执行路径与嵌套--user问题已按上游机制修复，最小子沙箱返回0；未关闭沙箱或改第三方二进制。下载临时用科大缓存后已恢复官方Flathub URL并核实GPG校验仍开启。GTK仍提示未取得硬件加速；向导后的3D视口、切片与打印未验证，没有代为接受协议或登录/连接打印机。最终自建测试GUI/发布/Bambu应用进程已退出，常规用户辅助服务保留。

完整备份、SHA和使用说明见applications/reconstruction_gui/JETSON_GUI_STATUS_20261116.md、BAMBU_STUDIO_JETSON_20261116.md与releases/Jetson-GUI-Bambu-20261116-verification.json。仅本地，无commit/push，HEAD9d7eb88未变。

## 2026-11-16 IP变化后手机连接恢复（Windows完成，Jetson包更新）

确认Windows当前WLAN192.168.1.105，原防火墙仍限制本机107，已备份并改为LocalAddress Any、RemoteAddress LocalSubnet，保留原Python/TCP8443/WLAN/Public限制并复核ActiveStore。GUI每3秒刷新网卡，原网卡换IP后重新绑定原服务、生成新二维码；断网等待同一网卡，不退到VPN；手动停止后不自动启动。手机保存具体地址，换IP仍需扫新码，无需更新v0.2.4。

额外修复旧发布测试的QSettings Native隔离问题，清理本次fixture配置后恢复当前WLAN/8443；新增真实设置不变断言。固定Windows Release构建、CTest3/3、真实loopback换IP/恢复/停止/身份/模型/Native配置保持、PowerShell防护与回滚测试通过。ARM64交叉构建完成，新包releases/Jetson-GUI-host-progress-20261116.tar.gz同时含昨日进度与本次修复，旧包保留；未连接或部署Jetson。没有真手机Wi-Fi扫码或真实DHCP改址验证，没有扫描/打印。详见applications/reconstruction_gui/IP_CHANGE_RECOVERY_20261116.md和releases/Windows-IP-Recovery-20261116-verification.json。仅本地，不提交推送。

## 2026-11-15 手机查看主机重建进度（Windows/Android完成，Jetson包就绪）

Android v0.2.4/code6新增“查看重建进度”，先连接设备，连哪个看哪个，切换清空旧值；独立只读页面显示阶段、实际分组数、耗时和完成/停止/失败，断线标记上次状态，离开/后台停止轮询。Windows固定Release已更新。主机通过鉴权GET /v1/host-status提供有界状态，GUI每秒写私有心跳，超过10秒视为不可用；不改核心算法或远程控制。

Windows相关CTest3/3、独立loopback服务集成、Python19项、Android构建/单元测试/Lint（0错误14警告）、Android16模拟器3项及最终截图检查通过。ARM64交叉编译完成、部署回归7项及Linux更新器4项通过，交付releases/Jetson-GUI-host-progress-20261115.tar.gz及校验文件；用户暂不方便开板，本轮没有再连接或部署Jetson，真机与K70实采待验证。APK单独保存releases/ScanCompanion-Android-v0.2.4-debug.apk，旧版保留。仅本地，不提交推送。完整文件范围和证据见applications/mobile_companion/HOST_PROGRESS_20261115.md及releases/ScanCompanion-v0.2.4-verification.json。

## 2026-11-14 Jetson 多格式点云同步（完成）

用户开机后明确要求同步。已从WSL严格验证既有SSH身份连接192.168.1.109，备份旧GUI/服务/私有身份及配置，候选验证后用--gui-only部署正式程序。新GUI为2491832B、SHA256 2abcb8acbb94b72508a271fddb9fcabf4d8fea18fd01d05cc48240023ed4d280，原桌面入口保留。PLY/ASC/XYZ/PCD/TXT导入选择导出、可见点云导出、手动对齐格式选择、非PLY副本发布均已上板。

11个候选和正式目录离线测试、cute807927点XYZ/PCD往返、临时loopback身份ASC转换+Python真实发布及启停/重启身份保持、X11导出和manual渲染、正式GUI启动检查通过；截图已检查。370个保护文件内容与权限完全一致，保留原CUDA/采集后端、私有库、标定、GUI设置和真实配对/模型。备份~/3drr-arm64-validation/gui_sync_20261114_formats/backup_before_deploy；未做硬件实采、真实手机扫码下载或打印，测试后GUI/服务未留运行。部署脚本纳入新格式测试，7项host检查通过。无commit/push，HEAD9d7eb88未变。详见[最新Jetson记录](applications/reconstruction_gui/JETSON_GUI_STATUS_20261114.md)。

## 2026-11-14 GUI 多格式点云（Windows 开发阶段完成）

按用户要求统一支持PLY/ASC/XYZ/PCD/TXT的导入、文件选择和导出；文本支持XYZ/XYZRGB，PCD支持ASCII/二进制/压缩，保留坐标与RGB。点云预览新增导出可见完整点云，编辑另存和手动对齐也能选格式；网格化输入、空场参考和发布入口同步扩展。非PLY点云在后台捕获并转换临时PLY副本，沿用现有手机协议，原文件不改。ICP/滤波/刚体变换/网格算法未改。

Windows固定Release入口已更新，SHA256 faf598b3f0decb803d05447ce4c17b397bac46990b79a904e6bdda0b1c5573f8；8项相关CTest、实际GUI XYZ导出和手动对齐渲染、临时身份ASC转换+Python真实发布联调通过。cute807927点经XYZ/PCD往返全部数据一致，原SHA未变。此开发阶段ARM64已编译，后续实际部署见上节；未做真实手机新一轮扫码下载或硬件实采。Android版本不动，无Debug、commit或push。详见[多格式点云记录](applications/reconstruction_gui/POINT_CLOUD_FORMATS_20261114.md)。

## 2026-11-14 Windows 扫码超时恢复

实测WLAN动态IP由192.168.1.104变为192.168.1.107，而原精准防火墙规则仍限定104；GUI/Python发布服务正常监听107:8443，本机HTTPS返回401。已在原授权范围内仅更新规则本机IP为107，保留Python314/WLAN/TCP8443/来源192.168.1.0/24/Public限制，用户重新扫码确认已连接。未改产品代码/版本、未编译或提交推送。根因与修复证据见HANDOFF顶部及GUI build/publish-firewall-{before,result}-20261114.json。

当前属于恢复连接，尚未实施长期固化：可调整防火墙规则不再固定本机IP，或在路由器做DHCP地址保留。IP变化还会影响手机保存的连接地址；前者避免防火墙失配，后者可同时减少重新扫码需求。未扩大防火墙范围或操作路由器。打印自动化继续暂停。

## 2026-11-13 暂停打印自动化开发

用户决定暂不开发自动切片和手机发起打印，打印由用户在电脑Bambu Studio中手动导入STL、检查参数、切片并发送。现有点云/STL收发与预览、已部署Jetson功能保留；不新增打印跳转或后台发送，不继续追问固件或进行打印联调，待用户重新提出后再恢复。离线切片验证脚本和结果保留为历史参考。本次只更新文档，未改产品代码或版本，未编译/测试，未提交或推送。

## 2026-11-13 H2S 手机操作、电脑后台：离线切片验证（历史，路线已暂停）

用户明确日常只在手机操作，允许电脑后台执行；Handy本地任务导入实测未跑通，固件/模式暂不清楚。本轮已用本机Bambu Studio2.9.1.70离线自动切片10mm方块，无电脑界面点击。发现并复现CLI任务机型编号缺失问题，在项目build内隔离原厂运行环境、提供其期望路径下的原厂H2S模型资源后，1.72s生成含O1S编号、G-code、预览图和耗时/耗材的.gcode.3mf。原安装和用户配置不变，未接打印机或发起打印。仅证明后台切片可行；手机任务接口和后台自动发送仍未实现/验证，不代表全流程完成。未构建新APK或修改版本，无commit/push。详见[离线可行性记录](applications/reconstruction_gui/H2S_MOBILE_PRINT_FEASIBILITY.md)。

## 2026-11-13 Jetson GUI 功能同步（完成）

用户在盘点后明确要求同步。已补齐 Linux GUI 本机服务管理，重新构建 ARM64 并覆盖正式 GUI；数据发布独立页/四种来源、二维码及连接文件、cute 底缘拟合封底、STL 导入预览及仅 STL 导出均已部署。GUI SHA256 9a4bee6a177dbbe13bfaf26d1fe11ceee9d91c78399bdbcfc6a8d8dc211af5d8，独立服务和 GUI 自带服务均更新。原 CUDA 后端/online_scan/标定/原私有库/配对身份/已发布模型共 366 个原保护文件内容和权限一致；备份位于 Jetson ~/3drr-arm64-validation/gui_sync_20261113/backup_before_deploy。原桌面快捷方式入口保留。

正式目录 10 个离线测试程序、临时 loopback 身份的 HTTPS 服务启停/二维码/重启身份保持、16 项 Python 服务测试、7 项 host 部署测试通过；cute 807927 点生成 207158 面、838 底部新增面、0 边界边，底缘拟合约 0.21 mm。X11 GUI/真实 cute 网格预览和合成身份发布页截图已检查；Windows 共享源码 Release 编译及发布页/网格两项回归通过。首次桌面冒烟写入的界面配置已从本轮备份恢复，并隔离后续检查配置，最终保护比对一致。未做硬件实采、新一轮手机扫码收发或打印。仅本地，无 commit/push，HEAD 9d7eb88 未变。自动切片及 Handy 链路仍待用户测试外部入口，尚未实现。详见[实机同步记录](applications/reconstruction_gui/JETSON_GUI_STATUS_20261113.md)。

## 2026-11-13 Jetson 与 Windows GUI 只读盘点（同步前历史）

已通过既有严格主机密钥校验SSH只读连接Jetson，实际GUI哈希仍为11月12日c4c17dd...，后端49132107...与T16CUDA部署验收相符，online_scan指纹也一致。扫描/ICP停止、测量拟合/清理/手动对齐等已同步；后续Windows数据发布页/连接手机、底缘拟合封平修复、STL导入预览及仅STL导出尚未部署Jetson。独立PLY/STL手机服务脚本存在但为旧版，审计时未见GUI或该服务进程运行。当前新发布页的本机服务管理在Windows分支，完整同步还需Linux适配，保留CUDA后端和既有配对/运行库。仅盘点，无重编译/部署/启动硬件或测试，不提交推送；详见[实机对照报告](applications/reconstruction_gui/JETSON_GUI_STATUS_20261113.md)。

## 2026-11-13 Android 版本递增为 0.2.3

用户要求第三位版本号加一。此前同名v0.2.1文件实际内嵌0.2.2/code4，本轮将app/build.gradle.kts升为0.2.3/code5并编译成功，另存releases/ScanCompanion-Android-v0.2.3-debug.apk，不覆盖其他现存版本。校验实际manifest版本及相同签名，程序DEX与上一包逐字节一致；仅版本元信息调整，沿用上一轮功能验证，不重复测试或启动模拟器。构建日志build/v0.2.3-build.log，独立验证JSON记录哈希。当前旧v0.2.1 APK在用户releases目录已不在，未擅自重建该文件；上一交付包副本保存在模块build/version-bump-previous.apk。仅本地，不提交推送。

## 2026-11-13 手机首页状态、文案与模型读取优化（本地完成）

在用户MainActivity.kt文字修改上实现本地模型数量动态更新及onStart刷新；保存未连接时按钮“连接扫描仪”，连接中禁用并提示，已连才“查看扫描结果”。已有保存设备说明改“已保存一台扫描仪，可直接连接”。大文件查看加入转圈及“正在读取较大文件，请耐心等待”。

定位“校验文件”实际还同步完整读网格生成缩略图，查看时又读一遍；现保留磁盘SHA完整校验，移除完成回调前重复解析，缩略图复用查看几何。STL ASCII改单遍扫描/复用数组、二进制改大缓冲记录读取，PLY减少分配，线框缓存按需生成。实际cute相同完整网格在Android16模拟器：STL26201→3986ms，PLY3195→1934ms，源SHA/坐标序列SHA/面数/范围一致；不代表K70实机耗时。

10项JVM通过，Lint0错误14已有警告；模拟器计数/按钮/新说明、等待提示、实体线框、完整模型比较与下载SHA/续传/身份拒绝相关检查通过，截图已打开看无裁切重叠。APK保持同签名并覆盖releases/ScanCompanion-Android-v0.2.1-debug.apk；保留用户文件名，其已有内嵌版本0.2.2/code4未改。本地验证JSON和[详细记录](applications/mobile_companion/MOBILE_MODEL_LOADING_20261113.md)包含结果。未改Windows/部署Jetson、未提交推送；真实K70待用户安装体验。

## 2026-11-13 三维模型预览与 STL 导出（本地完成，仅编译）

按用户截图，在现有“网格化&填充”页面左下新增“导入三维模型”，后台读取ASCII/二进制STL并复用现有视窗旋转/缩放/重置，不进行再次网格化。原点云生成流程保留。导入失败保留已有预览；导入不标为本次生成，保留发布页来源区分。原导出按钮改“导出三维模型”，仅允许STL并默认后缀，保护输入文件不原地覆盖；内部PLY保存接口保留供发布/离线工具使用。

修改mesh_page.cpp/.h、mesh_processing.cpp/.h与说明文档，未改网格化/封底核心。原MSVC/Qt/PCL配置Release编译及运行库更新成功，直接覆盖applications/reconstruction_gui/build/Release/reconstruction_gui.exe，无Debug或额外版本目录。按此前要求未运行验证测试、GUI或实际导入导出；日志build/stl-preview-build.log和stl-preview-runtime.log。未提交推送，原用户修改/数据保留。

## 2026-11-13 恢复固定 Release 程序入口

按用户要求，有效更新直接覆盖原applications/reconstruction_gui/build/Release/reconstruction_gui.exe，后续不另设版本目录。沿用已验证底座修复的ux-validation构建树，只改本地运行输出缓存为原Release，重建reconstruction_gui并补齐Qt运行库/手机服务；没有Debug构建。初轮base-fix/Release也为Release，旧目录保留。未改算法或重新跑测试，沿用本轮此前通过的网格回归与cute对照；不启动GUI/硬件，未提交推送。覆盖日志在build/base_cap_diagnostic/*-release.log。

## cute 平底网格修复（本地完成）

用户取消跨网段需求，改为实际检查cute clean点云的网格底座。复现默认Y轴裁切与真实底缘约13°倾斜不一致，以及封孔产生重叠三角形的问题。修正双精度凹轮廓三角化，新增默认“按底缘拟合平面”，保留轴向裁切和内缩；不改变源点云、标定、扫描解码或ICP。

cute同参数比较：旧默认277条共边方向冲突、376对底盖重叠；修复后的原轴向及拟合0/1/2mm均为0，开口边/超过两面共边为0。默认1mm版本207154面，拟合底缘RMSE约0.206mm，单独导出results/cute/mesh_base_fix/cute_clean_flatbase_1mm.stl。不能从数据确定外伸部分材质或胶厚，内缩会降低模型高度，尚未实际切片打印。

Windows GUI/CLI/相关网格回归编译与Qt运行库部署成功，网格回归最终通过，源SHA不变。当前入口applications/reconstruction_gui/build/base-fix/Release/reconstruction_gui.exe，旧qr-fix保留；未启动用户GUI/硬件、未同步Jetson、不提交推送。细节、初次合成样本失败及最终验证见[平底修复记录](applications/reconstruction_gui/BASE_MESH_FIX.md)。

## 2026-11-12 Windows 与手机连接超时已排除

用户反馈同Wi-Fi扫码后连接超时。实时诊断确认启用服务后监听192.168.1.104:8443，实际Python3.14；WLAN为公用网络，未见Python入站允许。经用户明确允许，添加精确入站规则ScanCompanion-WLAN-192.168.1.104-TCP8443，仅Public/WLAN、当前Python解释器、本机192.168.1.104 TCP8443、远端192.168.1.0/24，EdgeTraversal阻止；防火墙保持启用、网络类别不改。用户重试明确确认“已经连接成功”。规则保留供实际使用，GUI发布服务需保持开启。本轮未改产品代码、未重置身份、未读取凭据、未运行回归测试；仅本地文档记录，不提交推送。

## 2026-11-12 修复二维码生成失败（仅本地，只编译）

用户实际截图中已出现Windows工作站名称和地址，但连接码为空、状态提示“服务准备未完成”。定位到服务把pathlib.Path传给仅支持字符串/文件流的PyPNGImage.save；改为显式打开可写流并在Qt加载前关闭，身份和模型不改动。GUI失败提示按解释器、身份初始化、连接码生成、发布阶段区分，避免统一误导到Python/OpenSSL。

Windows GUI编译与运行库打包成功；新入口 `applications/reconstruction_gui/build/qr-fix/Release/reconstruction_gui.exe`，原输出保留，复用ux-validation构建树并仅改本地运行输出目录。日志 `build/qr-fix-{configure,build,runtime}.log`。关闭旧GUI、打开修复版后重新启用发布可复用既有身份。按用户要求没有运行验证测试、真实服务/扫码或读取私有凭据，不提交推送。

## 2026-11-12 “数据发布”主页面与二维码打包（仅本地，只编译）

按用户反馈取消独立发布弹窗，主窗口新增“数据发布”页签，右上角“连接手机”改为跳转该页。左侧为点云/网格四种发布入口、服务配置与状态，右侧为手机连接码和连接文件；切换页面不停止发布服务，仍可使用重建/网格页。保留来源与最新结果置灰规则，以及退出GUI时停止自有服务的处理。

用户确认电脑未显示二维码；原实现缺少可选二维码库时跳过生成。本次将已有qrcode8.2和PyPNG0.20220715.0纯Python运行源码及许可证纳入服务包，以PNG后端在本地生成二维码，不依赖当前Python额外安装qrcode或Pillow。先成功启用本机发布才生成图片；旧目录无二维码时重新启用补生成，不重置身份。CMake复制qr_vendor，THIRD_PARTY和精确许可文件白名单同步；无SDK/安装包/凭据入源码。

Windows GUI编译与Qt运行库打包成功，入口仍 `applications/reconstruction_gui/build/ux-validation/Release/reconstruction_gui.exe`，日志 `build/data-publication-page-build.log` / `data-publication-page-runtime.log`；只编译，未运行测试、GUI/扫码或服务验证，未展示真实连接码。仅本地不提交推送、不改APK或部署Jetson；使用说明见GUI README及WINDOWS_MOBILE_PUBLISH_20261112.md。

## 2026-11-12 Windows GUI 点云与网格发布（仅本地，只编译）

右上角“连接手机”新增四种明确来源：选择本地点云、发送本次最新重建点云、选择本地网格PLY/STL、发送本次网格化模型。新采集/重建开始使旧快捷来源失效；仅成功、非停止且本次写出的完成点云可启用；清理后优先对应结果。网格更换输入/参数、新计算或新扫描后失效，晚到旧任务不启用按钮；点击发送本次网格时用原saveMesh写临时副本，不要求手动导出，不改网格算法。

Windows 发布窗口接入本机网络/端口、Python/OpenSSL设置及已有HTTPS服务脚本，私有状态单独放用户AppLocalDataLocation/mobile-models；显式启用并复用已有身份，关闭发布窗口继续服务，退出GUI停止其自己的解释器进程。Python launcher先解析实际解释器，避免退出后遗留服务。发布生成快照与预览，原模型保留；手机需连接该电脑后刷新接收。仅Windows新增QtNetwork用于网卡枚举与脚本随GUI打包；Python新增向后兼容名称与类型校验选项，协议/Android不变。用户已将轴标签包改回v0.2.1覆盖旧包，本轮不改APK。

新版入口 `applications/reconstruction_gui/build/ux-validation/Release/reconstruction_gui.exe`，说明与文件范围见 `applications/reconstruction_gui/WINDOWS_MOBILE_PUBLISH_20261112.md`。按用户要求仅编译Windows GUI并补运行库，未运行测试、GUI验证或实机联调，不据此宣称收发已验证；不部署Jetson、不提交推送，原有修改与数据保留。

## 2026-11-12 手机 v0.2.1 查看器菜单美化（仅本地）

按用户反馈将“手机已保存”改为“本地模型”；查看器显示/更多及颜色、标准视角、模型信息、帮助、预览分享确认改为统一的圆角底部面板，使用主界面浅色/薄荷绿卡片与图标。删除更多/模型信息末尾的点云抽样说明。保持固定1像素点大小及原菜单操作，无新增依赖、协议或算法修改。详细文件与验收记录见 `applications/mobile_companion/UI_POLISH_20261112.md`；本轮仅本地，不提交推送。

最终APK/testAPK、9/9 JVM、Lint0错误/14已审查警告、Android16模拟器8/8通过；显示/更多/颜色/信息四张截图检查正常。首次模拟器启动和SystemUI异常遮挡造成的安装/像素/点击失败保留日志，恢复系统后全量通过。交付 `releases/ScanCompanion-Android-v0.2.1-debug.apk` 及verification JSON，新旧签名相同可覆盖安装，旧包保留；K70实机新版未验证，未操作Jetson或桌面GUI。

## 2026-11-12 手机 v0.2.0 简约界面与分步引导（仅本地）

按用户批准方案改为“我的模型 / 连接扫描仪 / 传输”，连接采用同一 Wi-Fi、扫描仪打开连接码、手机扫码三步图示；其他方式折叠，详细帮助按需展开。模型卡片以查看为主操作；查看器常驻复位/显示/更多、首次手势提示可关闭，预览可直接下载原件后分享。按追加要求，点云固定最小1像素，移除点大小调节和相关说明；网格线框等功能保留。

扫描仪 GUI 右上角及工具菜单新增“连接手机”，读取现有服务身份/二维码，不重置配对；支持导出连接文件和确认完成后的手动模型发布，源文件保留。新增窗口无硬件测试，并纳入ARM64构建/部署/验证清单。手机包名、Keystore配对格式和服务协议未变，新旧APK签名一致，可覆盖安装；本轮未在K70实机更新验收。

最终Android APK/test APK、9/9 JVM、Lint（0错误/14已审查警告）、Android16模拟器8/8通过，含真实点云/网格GL、续传/哈希/离线/只读分享及三步状态恢复/预览直接分享。Windows GUI独立Release、12/12 CTest、合成身份中文截图及无设备启动退出检查通过；ARM64交叉构建/ELF和本地模拟部署7/7通过。原Windows GUI正在运行造成原路径链接失败，未关闭用户程序，改用 `applications/reconstruction_gui/build/ux-validation/Release/reconstruction_gui.exe` 并补齐Qt运行库，原快捷方式保留。

交付 `releases/ScanCompanion-Android-v0.2.0-debug.apk` 及同目录verification JSON，旧0.1包保留；截图/日志在模块build目录，详细文件范围与验证见 `applications/mobile_companion/UX_VERIFICATION_20261112.md`。本轮未连接/部署Jetson，新增桌面入口仍待同步；已配对手机可用现有服务，不必重配。未新增采集、移动、打印或算法修改；沿用用户仅本地要求，不提交、不推送，原有未提交内容保留。

## 2026-11-12 T16 CUDA 完成并部署 Jetson

T16 相移/五位互补 Gray 解码和连续深度映射新增 CUDA 路径；CPU 保留先验修正、短缝/曲面恢复、点序、滤波、ICP 与融合，标定及质量门限不变。GUI 默认 auto 已在实际后端路径使用 GPU，无设备 auto 回 CPU，显式 cuda 缺少设备时失败；保留 Windows CPU 构建和旧 T40 CUDA。五组旧 David 共2,861,735个原始点，CPU/GPU的32份相位/深度/证据/点云文件及位姿一致，GUI参数另5份点云一致；部署后单组6份及三组5份点云再次一致。

Jetson原生最终CTest4/4、Windows最终Release及后端3/3通过；新自测覆盖极值索引、六种门限/光学模式、部分线程块、解析深度/ROI/缺失/零导数和取消。无GPU自动回退/显式失败通过，GPU工作时停止约0.11390秒无最终融合。GUI参数CPU/CUDA各3次三组完整回放，中位16.27734→12.91176秒，缩短20.67651%；CLI默认参数中位14.42095→11.00820秒，缩短23.66523%。均含启动/搬运/ICP/导出，不代表整圈硬件扫描。GPU后端SHA491321079091daa784f5039a50b39593738290a1ed5e4e329d0aeb9357a266fe，旧CPU基线在板端t16_cuda_20261112/cpu-baseline及deployed-cpu-backup；私有运行库/标定未变，GUI桌面已打开，手机服务和配对继续可用。详见 reports/T16_CUDA_20261112.md；未新采集、投影、旋转或打印。

## 2026-11-12 Jetson 实机同步与手机点云发布完成

已在 Jetson 部署最新共用 GUI（测量/拟合/编辑、清理、5位小数）、T16 CPU 并行及 ICP 停止修复；补齐 Linux online_scan 启动/回放取消和 cloud_cleanup_test 部署覆盖。旧程序/设置备份至板端 sync_20261112/backup_before_deploy，私有运行库和标定哈希不变；后端原生 CUDA 构建保留旧 T40 能力。板端后端4/4、GUI无硬件9/9及真实X11渲染/球板拟合通过，主机部署回归7/7。旧 David 前3组20份验证文件与位姿前后相同，最终95,984点；活动ICP/队列结束/在线链取消约1.21866/0.03191/0.16418秒，无后续组或最终融合。

独立 HTTPS 发布服务已部署并运行，板端16/16、跨LAN鉴权/指纹/原件哈希/三处续传/预览包围盒通过；板端新建私有身份，凭据未提交。发布旧数据完整大卫166,071点，红米K70用户确认已下载且能旋转查看。当前手动发布和手动启动，GUI自动发布/服务自启动/真机帧率温升未完成，未新采集或打印。详见 reports/JETSON_SYNC_20261112.md。同步完成后按用户新增要求继续做 T16 CUDA，此段仅记录 CUDA 开发前的同步基线。

## 2026-11-12 修复在线停止后继续增量 ICP

停止标记现贯通排队、重建、ICP 候选/迭代/近邻/法线及参考组重试；取消独立传播，等待所有候选线程退出，不作为普通配准拒绝继续尝试。修复重建队列结束后仍等待增量 ICP 时漏检停止的问题，显式停止丢弃排队任务，不启动后续组或最终融合，报告 complete=false；普通超时仍排空已完成采集。online_scan 同步取消离线回放及组间等待，并在标定就绪前后阻止已取消任务启动采集；GUI 停止提示同步更新。

旧 David16 离线回放：活动 ICP 取消 0.765 秒，队列已结束时取消 0.031 秒，等待新组取消 0.173 秒；online_scan 父子进程链取消 0.078 秒，加载标定期间取消 1.656 秒且未启动采集。正常前3组前后 5 份 PLY 逐字节一致，全局/相对位姿、参考组、点数/边界一致，最终 95,984 点。四种 ICP 模式取消传播、候选线程退出和队列满时取消均有回归；Windows 后端/GUI/online_scan Release、后端 CTest 3/3、GUI CTest 11/11、本地 ARM64 交叉编译通过。证据在 reconstruction_cpp/build/stop_checks_20261112；本机延迟不能外推为硬件保证。用户已删除的 cute 结果不再读取或恢复，未采集、未部署 Jetson。

## 2026-11-12 Jetson 同步与手机发布交接

新增根目录 `JETSON_SYNC_HANDOFF.md`，按11月6日已部署基线与当前55e1637源码梳理：同步GUI自动清理/测量编辑/拟合可视化及T16 CPU加速，新增手机HTTPS模型发布服务；保留网格导出与T40 CUDA，不把相位降噪/细节保留试验接入默认。列出源码/成品、备份构建、板端回放、K70配对/续传/离线验收和回退顺序。

特别标明现有ARM64部署/验证脚本未纳入 `cloud_cleanup_test`、普通完整部署可能用CPU后端覆盖原生CUDA、手机发布仍为手动流程。本文档任务未连接Jetson、未部署、未编译或执行硬件测试；后续同步和真机联调均待执行。

## 2026-11-12 Android 扫描伴侣首版制作与本地验证

用户批准开始制作，并确认红米 K70 / Android16；拓竹机型延后。新增独立 `applications/mobile_companion/`，原生 Kotlin / OpenGL ES3 手机端与 Python HTTPS 发布服务，不改现有 T16/ICP/位姿/融合或 Qt GUI。根 README 增加入口，立项书更新实施状态。模块 README/PROTOCOL/THIRD_PARTY 记录构建、使用、协议及依赖。

支持设备配对（文件/手填/ZXing扫码，无Google Play依赖）、TLS证书指纹/密钥、完成模型清单、原件/预览下载、Range/If-Range续传/SHA256、离线库、PLY/STL导入、名称备注、几何缩略图、删本机副本、三维交互/颜色/高度色/线框/坐标轴、截图与只读分享。网格默认读取原件、完整索引绘制全部三角形；超预算明确提示桌面简化，不静默丢面。SCN网格抽样预览明确标注。服务手动 `--completed` 发布不可变副本，不提供扫描、打印控制或源目录浏览/删除。

最终 APK/test APK 构建、9/9 JVM回归、Android Lint（0错误/13已审查警告）、Windows及WSL Linux各16/16服务回归、Android16 AOSP模拟器5/5仪器测试通过；仪器覆盖两类真实模型、客户端续传、离线/只读分享、本地导入删除保护、错误证书/身份/凭据、二维码、实际GL像素及Activity重建。APK签名核验通过，旧大卫469560点和历史178625顶点/334750面网格两份源SHA不变。日志/截图在模块本地 `build/`。修正过API27资源兼容、测试JSON转义和网格抽面缺失，最终保留完整三角形。

本地交付 `releases/ScanCompanion-Android-v0.1.0-debug.apk`（1319873字节，SHA256 `8afeba662910fa75cdab357583f61559ebb0c97c48d8c125db5cafbe27847bd2`）、`ScanCompanion-Jetson-Service-v0.1.0.zip`（19933字节，SHA256 `3517dc5caed716b863cb2f65949c7581a0789c4b54c318134ca22d0621121d59`）及校验JSON。源码包7文件/内部清单一致，不含数据、SDK、证书或配对密钥；成品仅本地。此为开发测试签名APK。

首版制作与本地验证完成；红米K70真机、Jetson实际部署、相机实拍扫码、局域网实机连通及3秒/30FPS/温升尚未验证。自动发现、实时流、远程扫描、打印和iOS未实现。原有及其他会话文件均保留，不混入手机提交；测试服务和模拟器已关闭。

## 2026-11-12 转向速度：T16 连续映射与曲面恢复并行化

单视角质量试验未达标后，用户选择“重建／拼接速度和等待时间”。先完成 T16 重建热点优化：在共享 `t16_reconstruction.cpp` 增加六段耗时日志，将连续映射中的独立行、固定半径内的独立曲面恢复候选交给 OpenCV 现有并行后端，最多 8 个分片。四档恢复半径仍顺序执行，每个候选仍使用原锚点、同一公式及累加顺序。恢复状态从位压缩 `vector<bool>` 改为字节，避免不同线程写共享位；接受计数使用线程局部计数及原子合计。没有调整滤波、采样、恢复门限或 ICP 参数。

旧大卫 004/005/006 三视角，共 2,038,167 个不同原始点，完成 11 次原版/计时串行/并行运行。55 份相位、深度、直接标记、原始 PLY、最终滤波 PLY 的 SHA256 在对应组完全一致；原始深度、XYZ/点序和直接标记还逐值匹配原 MATLAB 保存结果。JSON 数值/参数和各尺度接受计数一致。第 5 组串行三次 19.22966/14.85389/8.78278 秒，并行 9.77001/9.75863/6.33093 秒，中位 14.85389→9.75863 秒，缩短 34.30254%；最后相邻复测 8.78278→6.33093 秒。004 为 18.22576→9.71126 秒，006 为 15.75932→9.27488 秒。全部计时包含进程启动、标定加载、验证文件导出及点云滤波；本机其他任务导致波动，保留全部观测，不用最早冷启动 27.18641 秒作为提速分母。

最后一对复测中，连续映射 2.04422→0.61506 秒，曲面恢复 1.80030→0.57914 秒。Windows 现有 MSVC/CMake Release 构建及后端 CTest 3/3 通过；连续映射/曲面恢复中途取消分别约 0.37888/0.17043 秒退出，没有发布点云；本机现有 WSL ARM64 工具链交叉编译通过，未连接或部署 Jetson。117 份质量试验及共用源输入 SHA256 复查不变。GUI 默认后端路径已指向本次重建的 `applications/reconstruction_cpp/build/Release/ICP_reconstruction.exe`，无需新增操作模式。

本地速度报告 `applications/reconstruction_cpp/build/speed_20261112/index.html`，完整计时/输出哈希及边界在同目录 JSON/CSV，验证脚本、构建/CTest/取消/ARM64 日志在 `build/speed_checks_20261112/`。当前结论限于本机 T16 单帧，未测完整 24 视角扫描总耗时或 Jetson 运行速度。

## 2026-11-12 单视角相位降噪对照：无明显收益，停止微调

按用户要求只做一轮固定单视角试验。新增独立 MATLAB 函数 `trial_phase_filter.m`，未接入生产重建；仅在完整 3×3 直接测量邻域做循环相位加权平均，空间 σ=0.8 像素、相位 σ=0.08 rad，邻居深度差 ≤0.5 mm、相位差 ≤0.15 rad、相位修正 ≤0.03 rad。使用原实测标定/连续模型重新求深度，变化超过 0.1 mm 则保留原值。固定全部有效像素、孔洞和恢复点，不通过插值增加完整度。原相位重新求深度与所有直接测量的保存深度逐值一致。

使用旧大卫 004/005/006 三组及 ball6、board1，共 5 组。固定既有 ROI，由基线一次确定离群掩膜，前后使用相同保留点全量拟合。球面 305,211 点 RMSE 0.04017→0.03818 mm，改善 4.96430%，绝对仅 0.00199 mm；直径 38.06704→38.06736 mm（38.1 mm 为名义值）。平板 6,924,091 点 RMSE 0.26248→0.26221 mm，改善 0.10527%，绝对仅 0.00028 mm。大卫三个眼部高频起伏下降约 14%～16%，但固定视角外观未明显改善，孔洞不变；冻结原始近邻配对的跨视角距离也仅小幅变化。平板宽尺度残差分布仍在，不能把高频平滑认作几何精度提升。

预先设定的继续条件为至少一项球/板 RMSE 改善 ≥20% 且 ≥0.02 mm，另一项不退化超过 5%，大卫局部还需明显视觉收益。本轮未达标，停止相位微调，不调大滤波范围，不改 GUI/ICP/位姿/默认重建。用户已选择下一方向为“重建／拼接速度和等待时间”。

7 组合成检查通过（常量、梯度、噪声、循环边界、缺测、深度边缘、相位边缘）；805 邻域、651 个连续映射标量及 500 个原始相位样本独立复核通过，117 份输入 SHA256 未变。几何残差图采用全 ROI 点在 4×4 像素格平均着色，不插值；同视角图已检查。报告在本地 `applications/reconstruction_cpp/build/single_view_phase_20261112/index.html`，完整重建/评估/核验脚本及日志在 `build/single_view_checks_20261112/`。无新采集或 Jetson 部署。

## 2026-11-12 单方位细节保留离线试验

新增独立工具 `applications/reconstruction_cpp/trial_detail_retention.py` 和对应测试，读取旧大卫 24 组、14,347,001 次原始观测。候选限于已有 unknown 分类、仅一个 PAN 方位支持、零已保存冲突且有直接测量标记的点；重新读取 PS1～4/White/Black，核对原始采集目录、16 帧记录、深度/PLY 的 MATLAB 列优先点序和畸变回投。光学阈值为幅值 ≥8、对比度 ≥20、归一化调制度 ≥0.6、闭合误差 ≤0.1、六帧最大强度 <245；几何只使用源视角直接测量点，8 近邻最远 ≤0.5 mm、PCA RMS ≤0.06 mm、最小/次小特征值比 ≤0.05、视向余弦 ≥0.3。候选距支持主体参考 ≤1.5 mm，另做调制度 ≥0.8、距离 ≤0.75 mm 的严格对照。

第一轮允许依附全部支持点，1,949 次候选观测生成 965 个新增点，其中 472 点落在主体人工范围外，表明局部强信号/连续性也会带回背景。随后增加独立连通对照：支持点按固定零原点 0.5 mm 格做 26 连通，以原支持点数最多的分量作附着参考（414,525 点，全部 74 分量）；其余 5,789 个支持点仅不作附着参考，输出仍全部保留。筛选对全场一致应用，人工区域仅用于评价，未用框裁掉候选。

最终 1,045 次候选观测按固定零原点 0.2 mm 格平均，排除已有支持占据格，新增 454 点，试验输出共 420,768 点；原有 420,314 个支持点 XYZ 及顺序逐值保持。新增层、完整模型和严格模型分别输出无颜色 double XYZ PLY，没有插值补面。以普通输出到结果 ≤0.5 mm 近邻覆盖计，头发 99.60745%→99.79624%、眼部 96.66789%→97.33333%、肩部 97.68672%→97.79873%、底座 96.02859%→96.77800%；眼部恢复 271 个原未覆盖普通点，仍有缺口。主体人工框外支持/试验同为 4,538 点，新增为 0。严格对照仅新增 5 点，眼部覆盖 96.70718%，收益很小。

新增点到普通输出近邻 P95 为 0.11714 mm，无点超过 0.5 mm；这些是覆盖/邻近指标，不是准确率。框外计数只是背景风险代理，不能证明框内无散点。局部支持切平面复核仅有 29 个稳定邻域，其中 9 点法向偏移 >0.2 mm，其余邻域不适合该代理，弯曲/缺口也会影响结果，不能宣称无重影或尺寸精度提升。保留为独立试验，未集成 GUI，普通合并及现有去背景默认、ICP、位姿和融合分类均未修改。

27/27 项 Python 回归、编译与 CLI 检查通过。独立列向量齐次变换、逐点光学公式、623 次 SVD 几何检查、24 个暴力近邻、哈希格 BFS 主分量、候选分类、体素中心/计数及覆盖复核通过；247 份输入 SHA256 未变。PNG 已检查。本轮无 C++ 修改/重编、新硬件采集或 Jetson 部署。最终报告在本地 `applications/reconstruction_cpp/build/detail_retention_connected_20261112/index.html`，首轮消融在 `build/detail_retention_20261112/`，日志及独立核验脚本在 `build/detail_retention_checks_20261112/`；点云、原图和生成报告留本地。

## 2026-11-11 手机端三维扫描伴侣 App 立项

用户提出新增手机 App：接收 Jetson 发布的点云/网格，在手机查看模型，后续衔接拓竹 3D 打印并扩展其他功能；明确本轮先立项、不立即写代码，随后确认 Android 优先、后续支持 iOS。

后续澄清：用户目前只确定打印机品牌为拓竹，明确暂不考虑具体型号。立项按拓竹生态规划，不再将机型询问列为当前事项；具体机型/固件留到实际打印对接与实物验证阶段确认，不影响立项或手机接收查看阶段。

新增根目录 `MOBILE_APP_PROJECT_PROPOSAL.md` v0.1，整理定位、已有能力、首期范围、页面流程、发布职责、格式与单位、打印衔接、验收草案、风险和待确认项。建议先做局域网接收/下载/离线查看，再验证 STL 到 Bambu Studio 的打印交付，手机发起指定机型打印单独做接口和切片可行性验证。当前未确认具体打印机、手机基线及是否必须全程脱离电脑；不能承诺分享到 Bambu Handy 就能直接切片打印。

核对现有网格能力位于 Qt GUI 模块，可导出 PLY/ASCII STL，不能视为现成无界面 Jetson 发布服务；GLB/3MF 导出、手机协议与客户端尚未实现。原有 ICP、T16、位姿、融合默认和设备工作流均未修改。首期指标仅为候选验收目标，没有手机端性能实测。已查阅 Android、Bambu Lab/Studio、Khronos 与 3MF 官方资料并在立项书记录适用边界。

本轮仅修改立项与进度/本地交接文档，不创建 App 工程、不安装工具链、不编译或运行应用测试，不连接 Jetson、相机、旋转台或打印机。立项草案已整理完成，等待用户反馈和后续明确开发指令，不自动进入实现。

## 2026-11-11 普通合并与支持融合的同视角对比

新增独立诊断 `applications/reconstruction_cpp/compare_fusion_outputs.py` 及对应测试，读取原有两份输出、24 组局部点云、保存位姿和融合分类。全场、主体及头发/眼部/肩部/底座采用相同正交相机、比例、点半径和光照绘制；法向仅用于光照，不平滑坐标。人工区域的锚帧毫米边界完整记录，统计使用精确近邻及固定零原点 0.2 mm 体素，导出 HTML、PNG、JSON、来源 CSV 和输入哈希。可追踪上一轮逐点诊断，并核对原报告/源点云哈希，拒绝复用不匹配数据。

旧大卫普通输出 469,560 点，支持输出 420,314 点。支持融合明显减少背景散点，但眼部覆盖缺口更明显，主体形状与肩部轮廓大体保持。以普通输出到支持输出 ≤0.5 mm 近邻为覆盖口径，头发、眼部、肩部、底座分别为 99.60745%、96.66789%、97.68672%、96.02859%。这些是几何覆盖比例，不是尺寸准确率；人工区域内可能仍有散点，缺少覆盖不能直接视为坏点或真实孔洞。两份结果分别体素平均，不是严格子集，输出点数差不是删除原始观测数。

追踪全部 14,347,001 次来源观测，四区域未发现已有支持观测离支持输出超过 0.5 mm。眼部未覆盖的 12,870 次观测中，12,500 次支持不足、370 次已有冲突（跨组重复观测，不是唯一表面点）。主要来源第 4/5/6 组属于同一 PAN 位置的 75°/90°/105° 俯仰，其未覆盖且支持不足的 2,921/2,076/1,673 次观测全部仅有一个转台位置支持，其中 2,918/2,074/1,673 次具有直接测量标记。003→024 此前较大距离候选中的 7,212 个已支持点全部距最终支持输出 ≤0.15594 mm；配对差异不能直接当作最终模型缺口或删点依据。

本轮保持普通合并默认及既有自动去背景流程，保留支持/未验证/冲突分层，不调整 ICP、位姿或融合阈值。20/20 项 Python 回归、编译和 CLI 检查通过；独立 PLY 解析、列向量齐次变换、24 组来源计数、四区域统计、12 个暴力近邻及 0.25/0.5/1 mm 覆盖敏感性复核通过。62 份主输入和 3 份补充深度 SHA256 未变。图像已检查；本轮仅 Python 诊断，无 C++ 修改/重编、新硬件采集或 Jetson 部署。

本地报告：`applications/reconstruction_cpp/build/fusion_comparison_verified_20261111/index.html`；独立核验详情在同目录 `verification_details.json`，脚本和日志在 `build/fusion_comparison_checks_20261111/`。报告、点云和编译产物不上传。

## 2026-11-11 共同可见候选验证与首尾肩部复核

新增独立诊断 `applications/reconstruction_cpp/validate_common_visibility.py` 及对应测试，使用原 MATLAB v7.3 深度、直接测量标记、相机畸变模型和保存位姿，核对 PLY/深度点序及像素回投后生成几何可比候选。范围由视野、局部深度连续性、双相机表面朝向及源点云自身遮挡决定，不依据两组残差大小筛点。目标表面后方的点只标为遮挡疑似，仍计入关键指标。候选近邻 RMSE/P95 不作 5 mm 裁剪，最大值和超过 5 mm 点数在报告中明确显示。输出 HTML、CSV、JSON、逐点 NPZ 和热图；不改重建、ICP、位姿或融合。

使用旧大卫 007↔006、024↔003 和 020↔019 对照共 3 对 6 方向。007↔006 候选对称 RMSE 为 0.09317 mm，候选覆盖两组的 55.27081% / 34.21386%，总体一致性较好；020↔019 对照为 0.05760 mm，覆盖约 88%。首尾 024→003 为 0.06847 mm，但反向 003→024 仍为 1.13581 mm，对称值为 0.80460 mm，覆盖仅 15.28959% / 25.36061%。反向肩部残差没有被隐藏：530 个候选超过 5 mm，最大近邻距离 16.28808 mm，需结合可见性解释，不能只报较好方向或宣称首尾全部正确。

另读取已有融合分类作为佐证，不参与本次候选筛选。003→024 的 9,624 个超过 1 mm 候选中，7,212 个已有至少两个方位支持，2,412 个支持不足，没有多视角冲突；不宜直接删除这些肩部点或据此强拉配准。007→006 仅 8 个超过 1 mm 的候选，均已被原融合标为冲突。反投影检查中，003→024 的 10,818 个后方候选仅 173 个能在源深度再次查询，其余多数落在源缺测区，故不能把全部后方候选确认为遮挡。当前建议保留位姿，优先查看原有可见性支持融合，进一步区分局部遮挡/缺测和真实接缝问题。

15/15 项 Python 回归、Python 编译与 CLI 检查通过。新增合成用例证明 2 mm / 10 mm 故意错位保留，“遮挡疑似”标记不会降低关键指标。独立列向量齐次变换、相机 JSON 畸变投影及 48 个暴力近邻样本检查通过；逐点分类/统计/CSV一致。两档余弦/自遮挡参数敏感性检查中，007/006 方向 RMSE 约 0.09009～0.10519 mm，003→024 为 0.82056～1.42059 mm，首尾疑点仍存在。35 份主输入及 6 份旧融合佐证 SHA256 未变，三幅图和 HTML 浏览器截图已检查。本轮复用原科学计算环境，无 C++ 修改/重编、硬件采集或 Jetson 部署。

本地报告：`applications/reconstruction_cpp/build/common_visibility_20261111/index.html`；完整逐点数据、参数敏感性和旧融合佐证在同目录；核验脚本与日志在 `build/common_visibility_checks_20261111/`。

## 2026-11-11 旧大卫点云离线拼接质量诊断

新增独立 Python 工具 `applications/reconstruction_cpp/analyze_registration_quality.py`，读取已有局部二进制 PLY 和最终行向量位姿，对每组应用一次全局变换，计算精确双向近邻距离。输出 HTML、逐组/配对 CSV、JSON、统计总览及距离差异较大配对的双向三视图；HTML 数值显示 5 位小数，CSV/JSON 保留完整精度。所有点参与统计，绘图独立抽样。默认统计 ≤5 mm 范围内未裁剪 RMSE/P95，另记录 ≤1 mm 比例；灰色为超出对应范围，色标统一 0～1 mm。对称 RMSE 为两个方向 MSE 的等权平方根，按较差方向 P95 排序。只读分析，不改 ICP、重建、融合或 GUI。

使用旧 `multiview16_measured_20261105` 的全部 24 组、14,347,001 点，检查 23 条选中边和 9 条已保存首尾配对，生成 8 幅配对热图和 1 幅总览。当前数据没有保存逐次候选日志，工具明确标注缺失；局部路径未写入报告，使用显式 `--cloud-dir` 读取保留的局部点云。结果在本地 `applications/reconstruction_cpp/build/registration_quality_20261111/index.html`。

按本次全点、5 mm 范围、未裁剪口径，选中边 007→006 的对称 RMSE 为 1.45100 mm、较差方向 P95 为 4.13048 mm；020→019 分别为 0.10356 / 0.11602 mm。首尾 024→003 分别为 1.68229 / 4.36031 mm。首尾图和 007→006 图中，部分共同表面距离较小，大差异明显分布在侧面轮廓、头发边缘和底座等区域，需继续区分遮挡/视野差异与实际接缝错位；不能据此宣称 ICP 失败。原报告是 ICP 抽样、裁剪指标，与这里口径不同，原保存位姿和验收结果没有改变。

6 项合成回归及 Python 编译检查通过，覆盖 RGB PLY、变换方向/累积、双向统计、范围外分离、缺失/损坏输入、完整点统计、报告生成及输出防覆盖。独立按列向量齐次矩阵重新计算 3 对真实配对的全部点统计，另以 48 个暴力近邻查询核对 KD 树，误差在 1e-10 内；32 对 CSV/JSON 与逐组计数一致，27 份输入 SHA256 均不变。PNG 和本地 HTML 浏览器截图已检查。复用现有 Anaconda 科学计算环境，无依赖安装或版本变动；本轮无 C++ 修改，未重编 C++、新采集或部署 Jetson。核验日志在本地 `build/registration_quality_checks_20261111/`。

## 2026-11-11 拟合几何体、测量记录和五位小数显示

平面、球面拟合后默认叠加半透明几何体，可通过“显示拟合几何体”开关隐藏。平面使用全部拟合点在正交切向基内的范围生成边框和面片，箭头标明正法向；球面显示三个大圆、球心十字和直径线，标注球心与直径。几何体跟随视角，数据或选区变化时与当前拟合一起清除。窗口与截图使用不透明 framebuffer 合成透明面，避免 Qt 合成出现红边。

每次成功拟合自动加入本次会话的测量记录，切换文件、选区和类型后保留数值快照。记录窗口支持名称编辑、多选对比 RMSE 和球直径范围，以及导出全部或选中记录的 CSV；失败或过期后台结果不加入记录。删除记录只改变列表，选择历史记录不会改动当前点云。程序关闭前需通过 CSV 保存记录。按用户要求，距离、角度、坐标、轴向尺寸、拟合参数、几何标注、色标和记录对比统一显示小数点后 5 位，CSV 保留完整数值精度。

Windows Release 构建和 GUI CTest 11/11 通过，覆盖几何体青绿色像素及 framebuffer alpha、关闭几何体恢复偏差颜色、模型失效清除几何体、平面边界、记录重命名/多选/移除、批量及选中 CSV、特殊字符和源 PLY 保护。旧球体全量 305,207 点与选区 189,814 点产生两条真实记录，全量直径 38.06702 mm、选区直径 38.07659 mm，选区 RMSE 0.03605 mm。旧平板 1,384,795 点 RMSE 0.26244 mm，全部拟合点位于平面显示范围内。原生窗口和截图已检查，独立 NumPy 拟合及残差统计与 CSV 一致，源点云 SHA256 未变。最终 ARM64 GUI 与测试目标通过本机交叉编译；未部署 Jetson 或新采集。截图、CSV、日志和独立验证脚本在本地 `build/_archive/fit_geometry_records_20261111/`。

## 2026-11-11 拟合偏差着色与 CSV 导出

平面、球面拟合完成后自动进入“拟合偏差”颜色模式，负值蓝、零附近浅色、正值红。视图左下角显示对称毫米色标，范围为当前拟合点的最大绝对偏差，选区外显示灰色。平面正负沿拟合法向量，球面以球外为正。更换数据、选区、拟合类型或范围时清除旧结果，收起侧栏保留当前拟合，截图包含色标。

新增“导出拟合 CSV…”，保存实际加载的源文件路径、拟合范围、点数、RMSE、偏差范围、模型参数及色标范围。CSV 为 UTF-8，保留完整数值精度，支持带逗号及中文的路径。导出只接受 CSV 文件名。

Windows Release 和 GUI CTest 11/11 通过，覆盖正负颜色的实际 OpenGL 像素、结果失效、球面/平面参数、CSV 和 PLY 源文件保护。使用已有球体选区 194,702 点验证直径 38.073 mm、RMSE 0.036 mm，已有平板 ROI 点云 1,384,795 点验证 RMSE 0.262 mm。CSV 的点数、全部点的偏差统计、模型参数和色标范围与 NumPy 独立计算一致，两份源点云哈希不变。原生窗口色标和截图通过检查，ARM64 GUI 与测试目标通过本机交叉编译。本次使用已有数据，未部署 Jetson 或进行新采集。记录在本地 `build/_archive/fit_deviation_20261111/`。

## 2026-11-11 按提供的 Geomagic Wrap 按键映射操作

点云预览、网格和手动对齐共用的视图改为中键拖动旋转、Alt + 中键平移、Shift + 右键上下拖动缩放，保留滚轮缩放。测量和手动对齐使用左键拾取表面点。框选模式下左键累加选区，Ctrl + 左键取消框内选择，Del 删除当前单组内的选区。Ctrl + Z 撤销一次删点，界面移除独立撤销删点按钮。

Windows Release 构建与 GUI CTest 11/11 通过，覆盖累加/取消选区、Del 删除、Ctrl + Z 整批及混合撤销、中键旋转、Alt + 中键平移、Shift + 右键缩放和手动对齐左键拾取。原生窗口截图与实测点云选区流程通过，ARM64 GUI 与测试目标交叉编译通过。本次未部署 Jetson 或进行实机采集。记录在本地 `build/_archive/wrap_controls_20261111/`。

## 2026-11-11 区域框选、选区拟合与批量删点

点云预览的测量侧栏增加“框选区域”和选区点数。按住 Shift 并左键拖动矩形，穿透选择当前显示组的前后表面，包含显示抽样省略的点。已选点以橙色高亮，再次框选替换选区，旋转视图或切换测量模式保留选区，重新加载文件或切换显示组清除选区。

平面、球面拟合可以选择当前显示点云或框选区域。批量删除限当前单个显示组，一次撤销恢复一整批，支持与单点删除交替操作。导出沿用新文件名的 PLY 另存流程，保留剩余点的顺序、坐标和 RGB。

Windows Release 构建和 GUI CTest 11/11 通过。回归覆盖穿透前后表面、隐藏组排除、选区平面与球面拟合、选区变更时丢弃旧拟合结果、批量/单点混合撤销、RGB 与顺序恢复，以及 2,000,003 点超出渲染上限时的完整框选。实测球面选择 189,090 点，直径 38.081 mm、径向 RMSE 0.036 mm，与 NumPy 独立计算在显示精度内一致，源 PLY 哈希不变。ARM64 GUI 和测试目标交叉编译通过，本次未部署 Jetson 或实机采集。截图、日志与独立核验在本地 `build/_archive/region_selection_20261111/`。

## 2026-11-10 点云预览右侧测量下拉列表

“测量 / 编辑”在点云视图右侧打开下拉列表。选中模式后，对应按钮和分行结果显示在同一侧栏。预览的“高度”着色按当前点云坐标系的 Z 值计算。

Windows GUI `build` 根目录原有的历史验证子目录、日志、点云和截图集中移入同级 `_archive/historical/`，保留原文件名和子目录结构。原 `build/Release/` 和 CMake 构建入口仍可直接使用。具体移入项及隐藏的生成目录记录在本地 `build/_archive/organization_20261110.json`。

整理后 Windows Release 重新编译成功，GUI CTest 11/11。原生窗口验证了下拉弹出、侧栏位置与拟合结果完整显示，ARM64 GUI 与测试目标交叉编译通过。

## 2026-11-10 点云预览内置测量、拟合与编辑

测量迁入“点云预览”的可折叠“测量 / 编辑”工具区，共用当前视图。保留坐标、距离、夹角和轴向尺寸。新增平面拟合和球面拟合，后台处理当前显示点云组的全部有效点。平面输出法向量和正交距离 RMSE，球面输出球心、半径、直径和径向 RMSE。

“删除点”模式下可用 Shift + 左键删除单个显示点，支持逐步撤销。另存新 PLY 保留剩余点的坐标、顺序和 RGB，拒绝覆盖已有文件。

Windows Release 和 ARM64 GUI/测试目标交叉编译通过，Windows GUI CTest 11/11。用已有实测数据提取的球面和平板进行原生预览与拟合，球面直径 38.067 mm、径向 RMSE 0.040 mm，平板正交 RMSE 0.262 mm，均与 NumPy 独立计算在显示精度内一致。本次没有板端部署或实机采集。

## 2026-11-10 GUI 内置测量

新增“测量”页，可打开 PLY 或载入本次运行中最近一次完成的重建结果。使用 Shift + 左键拾取表面点，支持点坐标、两点三维距离与 XYZ 坐标差、三点夹角（第 2 点为顶点），以及当前显示点云的 XYZ 轴向尺寸。支持撤销、清空和复制结果。以项目的毫米坐标计算，轴向尺寸随当前坐标系方向和所显示的点云而变化。

Windows GUI CTest 11/11 通过。测量回归覆盖 5.000 mm 距离、90.000° 夹角、7 × 4 × 12 mm 轴向尺寸、坐标读取和切换文件后清空选点。模拟重建验证了“使用最新重建”可载入自动清理后的 PLY。

## 2026-11-10 第一次优化记录：GUI 自动去背景与转台

用户试用后反馈清理效果不错，将这项改动记为第一次优化。

单视角重建或多视角合并成功后，GUI 默认在后台自动检测转台底面并分离主体，另存保留原坐标和 RGB 的 `*_cleaned.ply`，在现有点云预览页打开。参数配置提供开关和可选单视角空台参考。清理失败时回退显示原始 PLY，并记录原因。

用户拍摄的 16 帧空台原图位于本地 `applications/PST16_CyclicGC/image_saved/platform/group_1/`。使用现有 T16 标定重建得到 57,944 点空台参考 `platform_reference.ply`，原图及采集元数据哈希核对一致。空台表面存在缺测，参考比对与底面检测可以配合使用。

已有 24 组大卫合并点云以自动底面模式清理，由 469,560 点保留 434,537 点。其中 34,972 点来自底面及下方，51 点来自分离背景。导出点的 XYZ 与源点云对应点逐值一致。真实平板用例保留板面，底面去除计数为 0。空台与大卫来自不同次采集，最终示例使用自动底面模式。对比图及清理点云在本地 `applications/reconstruction_gui/build/cloud_cleanup_validation/`。

Windows Release 构建、原生 GUI 启动及 CTest 11/11 通过。模拟任务覆盖默认清理、开关关闭、无效参考回退和多视角合并预览。ARM64 GUI 和测试目标通过交叉编译。实物验证使用已有采集数据。

## 2026-11-10 T16 实机反馈与平板斜带记录

用户反馈已用 T16 完成一次大卫的完整 360° 实机扫描，流程正常。当前版本用于物体扫描和演示，保留现有标定。平板斜带作为后续提高几何精度时的待排查项。

中距离平板三组倾角约 12.4°、20.2°、32.5°，共同区域平面 RMSE 为 0.180、0.171、0.151 mm。各组在相机画面的上半部复现相似斜向残差。以 `middle_2` 为例，在 4096×3000 画面中，斜带大约经过像素 (1025,925)、(1725,775)、(2425,575)，局部正残差约 +0.26 mm。原 `middle` 与 `middle_2` 的白图纹理配准显示板面纹理移动约 286 像素，低频残差按相机像素对齐的相关性更高。

对 `middle_2` 同一套 16 帧原图比较两路深度映射。在约 156 万个共同有效且排除恢复的像素上，逐像素标定与连续 s9/q1 的平面 RMSE 分别为 0.222、0.169 mm，分块残差相关系数为 0.939。两路均出现斜带，连续模型减小了起伏。这里记录的是平面形状残差。

用户怀疑棋盘纸周边的双面胶固定方式使中部翘起，尚未实测确认。后续如果需要进一步提高测量精度，先检查原棋盘平整度；如有必要，以平整棋盘另做一份深度标定，再用新旧标定重跑同一套 `middle_2` 原图对照斜带。数据和热图在本地 `applications/PST16_CyclicGC/advanced/` 下的 `analysis_middle_angles_20261110/` 和 `analysis_middle_2_mapping/`。

## 2026-11-06 当前状态：Jetson的T16同步与验证完成，整理Git同步

用户明确要求“Jetson已开机，将目前Windows进程同步Jetson，同步完将更新内容合并Git仓库”。本轮已授权该部署及相关Git提交/推送，取代此前本任务的Git禁令；仅提交已核验的T16及平台同步代码/说明，不上传SDK、照片、点云、标定二进制或编译产物。

Jetson局域网192.168.1.107、Tailscale100.66.244.122均连通；使用与历史地址192.168.1.106相同的已保存SSH主机密钥验证身份。未改系统网络或关闭主机校验。旧运行文件及界面设置备份在板端`~/3drr-arm64-validation/t16_20261106/backup_before_deploy/`。

已将T16原生模块和GUI默认设置扩展至Linux，Windows使用bcrypt、Linux使用OpenSSL校验同一标定SHA256。Linux在线启动器已接通16帧完成标记、采集计划、T16重建和可选visibility。跨平台首尾检查复用既有double精确近邻实现，规避Linux FLANN头文件冲突，不更改ICP求解和位姿累积。ARM64 GUI/采集/在线交叉构建成功，板端原生构建启用原有T40 CUDA，T16保持Windows已验证的CPU算法。

新GUI、16帧采集、在线启动器、原生后端及配套新标定/运行模型已部署至既有`~/3drr-arm64-validation/gui/`；私有Qt/Pylon/Cypress运行库未替换。板端4项后端CTest（含CUDA）与8项GUI/数据测试通过；单组采集CLI8项和24姿态14/16/18帧纯dry-run通过。真实X11/OpenGL点云预览通过，新版GUI已在当前桌面启动，未连接相机、投影或运动。Windows同步回归GUI10/10、后端3/3、capture CLI1/1通过，部署脚本主机回归6/6及bash语法通过。

实际照片回放group_001～004完成4/4配准与可选visibility、首尾3/3通过；另重建group_013。5组全部深度、XYZ、有效掩膜及直接证据与Windows逐值完全一致，最大差0。4组跨平台全局位姿最大差6.22975449e-10，位姿参考链通过；fusion逐点分类一致，最终merged同为166071点、XYZ最大差3.814697265625e-6mm，supported82800点、最大差4.76837158203125e-7mm。最终输出受浮点舍入影响，不声称全部文件逐字节相同。本轮Jetson没有重新解码全部24组，也没有实机精度或采集验证。

部署SHA256、数值/融合对照、构建测试和回退记录在`applications/reconstruction_gui/build/jetson_t16_sync_20261106/`；说明`applications/reconstruction_cpp/reports/JETSON_T16_SYNC_20261106.md`。当前Git个人分支`codex/platform-entries-and-scan-diagnostics`，远程为本项目GitHub，fetch后与远端无分叉。本条随经验证的T16同步源码提交；提交及推送结果由任务结束消息报告，不推送main/master，不自动合并PR。无关未跟踪诊断、只读本地显示辅助、标定/照片/点云/SDK/编译产物不纳入提交。

## 2026-11-06 当前状态：Windows GUI的T16集成完成，等待实机验证

用户已确认“T14”为口误，要求刚查看的T16版本替换Windows GUI旧T40全部采集/重建入口；Jetson暂不改动。用户认为普通merged最完整，visibility虽减少少量异常却造成缺失，因此保留为可选功能，默认关闭。

已完成原生C++ T16移植和Windows GUI接线：单组采集、单组重建、单视角采集重建、24组旋转采集、演示、已有多视角重建与360°并行采集重建全部使用16帧grouped配置。GUI运行不依赖MATLAB或Python；MATLAB只用于一次性导出配套运行参数和数值参考。新模块仅WIN32构建，Jetson默认值、旧解码/CUDA、启动器及部署未改动。

Windows GUI默认新实测标定`PST16_CyclicGC/matlab/depth_results/calibration_measured_20261105/depth_calibration_t16_cyclic.mat`和其`continuous_mapping/native_runtime.yml`。原相机内参不变，连续模型仍s9/q1，运行时校验标定SHA256。旧T40设置迁移并持久保存非空新路径，空历史路径会恢复；原图留存/临时原图清理及原有粗配准导出规则保留。默认曝光60000μs、LED390mA、局部体素0、统计滤波关闭、ICP体素0.75mm、最终体素0.2mm。普通merged默认；额外visibility输出均为无RGB版本。

验证根目录`applications/reconstruction_gui/build/t16_integration_20261105/`。24组新原生pipeline的全部深度、XYZ、点序、有效掩膜及直接测量证据与MATLAB完全一致；24个全局位姿相同，469560点merged文件逐字节一致。三类fusion分类与XYZ全部一致（支持420314、未知58793、冲突8002），首尾9/9通过。438份源输入哈希不变，有意重建的ICP EXE不计为不变输入。见`native_pipeline24/matlab_equivalence.json`及`fusion_equivalence.json`。

真实Windows online_scan离线回放4组，完成16帧发布/队列/增量ICP，4/4成功、3/3首尾检查；关闭导出时无原图/maps/局部点云副本，内部cache清理。生产者首组后以23失败的检查通过：保留完成组、不发布最终merged。错误运行参数、错位相移、旧T40图组和重建中取消全部拒绝。GUI回归覆盖所有任务参数、可选fusion、旧设置迁移及失败存储行为。

最终Windows Release编译完成，GUI CTest10/10、后端3/3、采集CLI1/1通过。空路径迁移修复及CLI拒绝混用旧质量开关均完成复测；最终EXE额外回放2组成功，报告明确16帧、光学门限启用、旧深度后处理关闭，未手动传旧过滤开关也默认普通merged。Qt弹窗来自此前检查误用offscreen（部署只有windows插件），正常Windows模式已再次启动/退出成功，Qt DLL/插件与原6.5.3一致；不需要重装。现有快捷方式指向新版`applications/reconstruction_gui/build/Release/reconstruction_gui.exe`。报告`applications/reconstruction_cpp/reports/WINDOWS_T16_GUI_INTEGRATION_20261106.md`记录实际边界。

清理已完成：回放测试的80张照片副本先与源文件SHA256核对，再连同可再生测试数组清理，共6533853160字节（约6.085GiB）。清单为验证根目录`cleanup_completed.json`；保留原图/旧结果、最终有效PLY、JSON/CSV/日志、任务前备份，以及`native_pipeline24/group_maps/`全部24组复算深度和直接证据。首次自动审批误将保留目录识别为删除范围而拒绝，未执行删除；只读核对清单不含保留目录或其父目录后，限定范围的清理已通过并完成。

主要新增`t16_reconstruction.cpp/.h`、`verify_t16_reconstruction.py`、`export_t16_runtime.m`；修改GUI主窗口/路径校验/回归、ICP接入点、Windows在线启动器、capture_once的可选GUI命名、完成标记辅助函数和Windows构建入口；文档与HANDOFF已更新。最终源码/二进制指纹、差异审查记录保存在验证根目录。

尚未用新GUI实际连接相机、投影仪或运动平台采集；没有硬件验证或绝对精度新结论。未操作Git，无提交或推送，继续遵守用户既有禁令。Windows集成与本地验证全部完成，停止于此，等待实验室实机反馈；不继续Jetson或其他试验。

## 2026-11-05 补充：支持类点云已导出无颜色版本

用户观察：普通merged完整度和细节最好，supported尚可但空洞较多；T16相比T40明显减少夸张异常点，merged局部仍有异常。用户要求先查看无颜色supported，本轮仅完成此导出，不调整融合门限或重建算法。

文件：`applications/PST16_CyclicGC/matlab/results/multiview16_measured_20261105/fusion/fusion_supported_no_color.ply`。从同目录`fusion_supported.ply`移除RGB属性，保留全部420314点；全部XYZ字节及点序与源文件一致，源文件完整字节不变。核验记录`no_color_export_verification.json`，结果README同步更新。没有重新采集、配准、融合或编译，没有Git操作及新提交/推送。等待用户观察后通知下一步。

## 2026-11-05 当前状态：David16的24组新标定多视角处理完成，等待下一步

用户指定`applications/PST16_CyclicGC/image_saved/rotary_objects/david16_trial_order_fixed`，要求该多视角也用新的标定结果处理。本轮仅离线重建/配准/融合，不采集、不投影、不运动，不修改原图/旧结果/默认标定路径，不操作Git。

输入已核对24组、16帧、grouped顺序、8方位×3俯仰；该目录照片为修正命名后的硬链接，共享原david16_trial数据，禁止覆盖。384张BMP及48份组级元数据、采集计划/事件/说明、新标定/模型与现有ICP程序共439份输入哈希记录在新输出根目录input_manifest.json。

输出：`applications/PST16_CyclicGC/matlab/results/multiview16_measured_20261105/`。入口`matlab/build/depth_validation/run_measured_david16.m`，调用现有`run_t16_multiview`的reconstruct模式，显式传入`depth_results/calibration_measured_20261105/depth_calibration_t16_cyclic.mat`及配套`continuous_mapping/continuous_model_s9_q1.mat`。

沿用此前完整16帧流程：全部相位恢复、exhaustive候选、0.75mm ICP体素、0.65最小重叠、0.5mm最大配准RMSE、首尾方位检查、1mm容差/至少2个不同方位支持的visibility融合、0.2mm输出体素；不另做加权表面实验，不放宽阈值。`multiview_once.m`仅补充向C++传递实际calibrationFile用于报告元数据；本模式读已重建局部PLY，不在C++重复应用深度标定。

日志：`matlab/results/multiview16_measured_20261105.log`与输出目录run.log。MATLAB成功完成24组重建、24/24配准、9/9首尾方位检查及visibility融合。没有恢复组或未解决组，没有放宽阈值。全局位姿优化尝试后未通过原验收，保留原配准位姿，最终改变量为0，没有强行优化或新增闭环优化器。

| 指标 | 旧16帧标定结果 | 新实测标定结果 |
|---|---:|---:|
| 接受配对RMSE中位数/最大值(mm) | 0.155635 / 0.226622 | 0.151587 / 0.207513 |
| 最小配对重叠率 | 0.784054 | 0.786235 |
| 首尾9对RMSE范围(mm) | 0.313425～0.368558 | 0.226935～0.273542 |
| 普通合并输出点数 | 543458 | 469560 |
| 支持类融合输出点数 | 474645 | 420314 |
| 未验证/冲突输出点数 | 71879 / 23465 | 58793 / 8002 |

建议先查看新输出`fusion/fusion_supported.ply`；普通合并为`registration/rotary_icp_merged.ply`，全部24组新局部点云在`local_clouds/`。旧基准为`results/multiview16_20261104_185807_299/`的普通配准及visibility融合，不与另外的加权表面实验混用。新旧首尾一致性改善，但David无外部真值，不以配准RMSE代替绝对精度。正侧面预览已检查，仍可见少量背景散点，未自动裁切或人工剔除。

Python独立核对24/24组：PLY点数与有限坐标、旋转正交/矩阵方向/参考链累积、像素与深度对应、直接证据有效性、融合分类互斥完整性及CSV计数、最终点云均通过。每组抽查5000点的像素回投最大误差0.000076677px，位姿累积最大误差5.685e-14；全部439份源输入SHA256不变。记录`verification.json`、`new_old_summary.json`、`input_manifest.json`。本轮只运行已有Release引擎，未改C++或重新编译，没有硬件验证。

成功后保存24份`reconstruction_stats.mat`，清理24份可再生`reconstruction_results.mat`，共194174473字节（约185.18MiB），清单`cleanup.json`。保留全部24份`continuous_mapping.mat`（深度+直接测量证据）、局部PLY、位姿及融合资料供复算。入口`run_measured_david16.m`和核验脚本`summarize_measured_david16.py`保留在`matlab/build/depth_validation/`。

新输出README、结果目录索引及多视角README已更新，默认标定路径未切换，原图与旧结果保留。本轮未执行Git操作，无新提交/推送；继续遵守用户既有Git禁令。用户指定重跑已完成，等待下一步，不继续无关试验。

## 2026-11-05 上阶段完成：全部19组新标定精度检测与清理

已按用户纠正“所有组都做新的精度检测啊”完成：球7、平面板6、立方体6全部使用新实测棋盘标定与配套模型，全部19组重新做全ROI几何拟合。不是只展示旧数据，也不是只保留新标定最好的几组。报告、清理和本进度已完成；停止继续重建/试验/默认路径切换，等用户明确通知下一步。

### 当前正式结果

新结果根目录：`applications/PST16_CyclicGC/matlab/results/geometry_accuracy_measured_20261105/`。每组为`<类型>/<组名>/cloud_continuous.ply`。ball1/4/6已核实相同新标定/相同参数的完整PLY复用，其余16组新重建；19组均重新拟合，前次共有像素3组统计没有代替本次全ROI结果。

新标定：`matlab/depth_results/calibration_measured_20261105/depth_calibration_t16_cyclic.mat`；模型为同目录`continuous_mapping/continuous_model_s9_q1.mat`（相对PST16_CyclicGC）。仍为实测横向250/13mm、纵向19.25mm，原内参不变。原图、解码/恢复门限、固定ROI、拟合规则不变，额外平滑/纯插值预览关闭，没有按标准件结果调模型。

`applications/几何精度报告.md`第9节现已替换为全部19组新标定结果，含全部18个立方体面、19组点数和全组汇总；第10节列出全部19组新旧逐组对照。旧19组CSV/MAT/PLY与完整旧章节保留于`geometry_accuracy_20261104/`，原第1～8节历史字节前缀哈希不变。

| 指标 | 新标定完整组集 |
|---|---:|
| 球体平均直径 | 37.973599mm |
| 球体平均有符号/绝对直径误差 | -0.126401 / 0.126401mm |
| 球体最大绝对直径误差 | 0.182607mm |
| 球体平均球面RMSE | 0.041635mm |
| 平面板平均/最大RMSE | 0.254159 / 0.262488mm |
| 立方体18面平均RMSE | 0.073687mm |
| 立方体每组最大正交误差均值/总体最大 | 0.328959° / 0.351492° |

球6/7在本次拟合中低于0.0381mm参考限，其余5组未达到；没有声称全部组或整机全范围1/1000。球1/2/3、4/5、6/7同姿态重复统计已完整列入，不把跨姿态标准差当固定姿态重复性。

### 实际执行与验证

入口`matlab/build/depth_validation/reconstruct_measured_standard_objects.m`，日志`matlab/results/reconstruct_measured_standards_20261105.log`。`analyze_standard_objects.m`增加可选结果根目录/标定参数，保留旧默认兼容；`verify_standard_objects.py`增加目录参数；`write_measured_standard_report.py`从已验证CSV生成完整报告，算法规则未改。

MATLAB全部19组/18面分析成功；Python独立读RGB PLY按拟合掩膜复算点数、RMSE、分位数、峰谷值、球径误差和法向夹角，19/19组、18/18面通过，绝对数值容差1e-8。三类新原图叠加总览已检查。326份源输入（304张原图、19份采集记录及标定/模型/ROI）SHA256不变；新19份/旧19份点云哈希不变；3份复用新点云与来源逐字节一致。结果与检查JSON均在新根目录。

### 清理与下一步边界

16组新重建的32份大型可再生MAT由批处理逐组删除，完成报告后再检查剩余0份，清理记录为新根目录cleanup.json。原图、旧/新有效标定、共享相位缓存、所有有效PLY/CSV/掩膜及诊断保留。上阶段已清理的17份重复相位缓存与465.734MiB清单继续保存在maintenance_20261105，不重复计算为本轮释放量。

目录索引`matlab/results/README.md`、新结果README及新标定README已更新。默认重建/多视角仍指向旧标定，没有自动切换；24组多视角与硬件未在本轮重验。未执行C++编译或Git操作，无新提交/推送。当前授权工作全部完成，等用户通知，不再自动研究或补跑。

## 2026-11-05 历史整理：此前仅恢复旧19组展示（已由上节新检测替代）

用户最新要求：“精度报告取消展示最好的几个结果，把所有组都展示。写完精度报告把文件目录清理一下，更新项目进度文件。等我通知下一步工作。”本轮已完成这些整理工作，停止继续试验/重建/标定切换，等待用户明确通知。下方历史章节中的后续建议均不是自动执行授权。

### 精度报告当前口径

- `applications/几何精度报告.md`第9节取消最优三组展示，完整列出旧19mm标定下球7、板6、立方体6共19组，按原编号排列；立方体18面完整残差表、全部19组点数和全组汇总均恢复。
- 球1/2/3、4/5、6/7的同姿态重复分组及组内统计已写入，跨姿态统计不当作固定姿态重复性。
- 第10节完整展示已有的新实测标定ball1/4/6三姿态对照；这三组是在试验前选定的姿态代表，不按精度挑选。明确说明其余球、所有板/立方体尚未使用新标定重建，不虚构缺失数据。
- 原第1～8节历史内容保留，旧标定完整19组CSV/MAT/geometry_summary.json保持不变；`geometry_accuracy_20261104/geometry_accuracy_report_section.md`同步为第9节完整组集版。

### 本轮清理

报告写完后完成清理，释放488357937字节，约465.734MiB。清单与数值审计在`applications/PST16_CyclicGC/matlab/results/maintenance_20261105/`。

- 逐数组确认17份早期相位缓存与当前保留的`depth_results/calibration_20261103_170820_289/phase_cache/`完全一致，删除重复缓存；MAT头时间不同，未仅用文件哈希断言数组相等。
- 移除清空后的`depth_results/calibration_20261103_164500_550/`（仅失败尝试的重复缓存，没有有效标定MAT）。保留`calibration_20261103_164536_847/`有效深度MAT、质量CSV/图，并添加保留缓存的复用说明。
- 清除Python/字体生成缓存、两个空临时目录、两个空日志以及可由核验脚本自动生成的block_reference_runner.m副本。
- 原图、旧/新有效标定、当前共享相位缓存、所有有效PLY/CSV/掩膜、配准融合与验证结果保留。没有改动算法或再次运行重建。

### 目录与使用状态

新增`matlab/results/README.md`作为目录索引。完整标准件结果：`results/geometry_accuracy_20261104/`；新实测标定三姿态结果：`results/measured_calibration_validation_20261105/`；映射对照：`results/ball_mapping_comparison_20261105/`；棋盘审计：`results/board_pose_audit_20261105/`。

新标定在`depth_results/calibration_measured_20261105/`，应与其中的`continuous_mapping/continuous_model_s9_q1.mat`配对使用。默认主重建/多视角仍指向原标定，没有自动切换。本轮停止于文档整理与清理完成，不继续补跑其余组或24组流程。

实际检查：报告7/6/6组及18面/19组点数表完整、CSV汇总一致；17份相位缓存MATLAB数值相等检查通过；清理后对有效文件及哈希再核对。本轮没有C++编译、硬件验证或Git操作，无新提交/推送；继续遵守用户既有Git禁令。

## 2026-11-05 最新进度：实测棋盘重标定与球体三姿态验证完成

用户整板实测：横向13格250mm，纵向10格192.5mm。已使用横向19.2307692308mm、纵向19.25mm重标定；保持原相机内参/畸变和相位解码配置。未按球径调尺度或调模型阶数，没有Git操作。

修改`applications/PST16_CyclicGC/matlab/depth_phase_calibration.m`：默认格距改为实测横纵值、支持受限calibrationRequest参数/相同参数缓存复用、统一角点去畸变与畸变重投影，并固定内参优化R/t。新增`checkerboard_world_t16.m`与`refine_t16_board_pose.m`。按本批纸横向近图像水平的条件，处理Z4～Z7的局部角点坐标转置，避免横纵格距贴错轴。合成已知姿态/不同格距/90°编号转置/变换方向与原深度回归已通过。

新标定：`applications/PST16_CyclicGC/matlab/depth_results/calibration_measured_20261105/depth_calibration_t16_cyclic.mat`；配套新模型同目录`continuous_mapping/continuous_model_s9_q1.mat`。有效深度表5705234像素（46.4293%）；9组重投影误差1.670～3.755px。模型仍s9/q1、350277棋盘样本训练，旧模型仅提供整数相位循环标签，球体未参与拟合。9组留一平面精确逆解深度RMSE组均值0.325686mm（参考来自棋盘位姿，不是外部真值）。

用户确认球1/2/3同姿态，4/5同姿态，6/7同姿态；取1/4/6代表三种，在两标定共有的直接测量像素与共同MAD内点上配对验证：

| 组 | 共有点数 | 旧直径误差(mm) | 新直径(mm) | 新直径误差(mm) | 旧/新球面RMSE(mm) |
|---|---:|---:|---:|---:|---|
| ball1 | 323550 | -1.220207 | 37.918131 | -0.181869 | 0.049829 / 0.044479 |
| ball4 | 314062 | -0.919448 | 37.972926 | -0.127074 | 0.037404 / 0.038634 |
| ball6 | 303519 | -0.892971 | 38.062802 | -0.037198 | 0.039532 / 0.039972 |

三组绝对直径误差均明显降低，表面RMSE整体仍约0.04mm；ball4/6有小幅RMSE上升，不能称所有指标均改善。按0.0381mm参考限仅ball6的本次拟合误差低于限值，ball1/4未达到，不能宣称全工作范围1/1000。

完整结果/说明：`matlab/results/measured_calibration_validation_20261105/README.md`，六条旧/新拟合CSV/JSON、两个verification.json、输入与输出哈希均在同目录。每组`cloud_continuous.ply`为新标定完整点云；`cloud_old_common.ply`/`cloud_new_common.ply`为本次相同像素的旧/新球体点云。63份既有原图/旧PLY/旧标定/旧模型/相位缓存/相机内参SHA256均未改变。

执行脚本位于`matlab/build/depth_validation/`：`test_t16_board_pose.m`、`recalibrate_measured_t16.m`、`fit_measured_continuous_t16.m`、`validate_measured_t16_balls.m`、`verify_measured_t16_calibration.m`及`verify_measured_t16_balls.py`。MATLAB重标定、新模型、三组球重建成功，数值与像素复核通过（1e-8），9组R正交/平面方向及内参不变检查通过。从原相位干净重算1025～1152行的16行分块参考，与128行主表10个变量逐元素完全一致。

最初小分块全表较慢，停止的临时HDF5表不可读，没有用它当有效结果；独立重算参考后通过分块检查。旧模型整数幂次的读入类型问题已修正，后续模型与球验证成功。中断表和参考表、球体大型中间数组均已清理（cleanup.json），原有效标定与相位缓存保留。日志在results下`recalibrate_measured_20261105.log`、`measured_model_and_balls_20261105.log`和`measured_calibration_checks_20261105.log`；前两份含已处理问题，最终状态见两个verification.json和检查日志。

当前默认重建/多视角仍指向旧标定，本轮通过请求参数覆盖使用新标定，没有自动切换未重验流程。正式精度报告第9节的最优三组数值未替换，仅增加新标定验证链接与版本说明；其他球组、平面板、立方体及24组多视角尚未用新标定重验。未运行硬件或C++构建；遵守Git禁令，未检查/提交/推送/合并。

## 2026-11-05 最新进度：打印棋盘与T16位姿审计，尚未改动正式标定

用户补充：镜头光圈/焦距完全未变；自打印棋盘标注20mm、此前实测约19mm；用双面胶贴较平板。用户不在实验室，目前不能复测横向连续10格/纵向8格长度。不能据此假定格距精确、打印各向一致或纸面无起伏，也不能直接认定打印板是根因。

只读MATLAB检查：现有T16标定保存的squareSizeMM确为19；其内参与原`reconstruction_matlab/cameraParams.mat`完全一致（IntrinsicMatrix差值0）；原相机标定平均重投影误差0.538029245px、15张图、3000×4096，原WorldPoints格距15mm（不能自动用于当前19mm棋盘）。

已发现具体软件问题：本机MATLAB的extrinsics要求去畸变角点，当前`PST16_CyclicGC/matlab/depth_phase_calibration.m:277`却直接传入原图角点；第280行worldToImage默认不加畸变却与原图角点比较。审计复现9组原R/t和原误差后，统一坐标口径再做独立诊断。旧记录2.48～10.02px不能直接当成口径正确的原图重投影误差；原位姿加畸变后为7.10～14.15px。

使用现有9张18.bmp，不删角点：正确去畸变后初始位姿误差2.08～10.08px；固定原内参与19mm格距、仅非线性优化R/t后误差1.75～3.94px；更宽松自由单应性仍有1.64～3.29px、留出1.87～3.00px。9/9优化正常收敛。残差仍可能包含纸面/打印变形、角点定位或相机畸变模型误差，尚不能唯一归因。优化位姿光轴平面深度相对原值变化-4.29～+0.85mm，但未验证三维真值或球径改善。

报告/结果：`applications/PST16_CyclicGC/matlab/results/board_pose_audit_20261105/README.md`、两个CSV/MAT及source_overview.png。新增诊断脚本：`matlab/build/depth_validation/audit_t16_board_poses.m`、`inspect_t16_board_geometry.m`（相对PST16_CyclicGC）。现有MATLAB运行与CSV完整性/收敛检查通过。没有修改正式标定入口或既有标定文件、没有重建新深度模型、没有运行硬件/C++编译/Git。本轮是审计结果，不是精度修复验收。

后续：在独立新标定中修正角点与重投影的畸变坐标口径，再用ball1/4/6检验尺寸；精确棋盘尺度与横纵比例待用户回实验室后多格测量，不擅自把19改20或用球径反推尺度。原正式精度报告保持各类最优3组。

## 2026-11-05 最新进度：球体三姿态映射对照完成

用户确认ball1/2/3为同姿态重复、ball4/5为第二姿态、ball6/7为第三姿态，并授权“先试试方法1”。已取ball1、ball4、ball6分别代表三种姿态，对比原逐像素映射和当前连续映射。

每组只解码/重建一次、同时生成两种映射；使用同一相位/标定/相机模型及原椭圆ROI。比较仅限两种映射共有的直接相位测量像素，排除恢复新增点；各自4σ MAD内点取交集再重新拟合，最终两侧像素和顺序完全相同。

| 代表组 | 共有点数 | 原映射直径/误差/RMSE(mm) | 连续映射直径/误差/RMSE(mm) |
|---|---:|---|---|
| ball1（对应姿态1/2/3） | 317161 | 36.286033 / -1.813967 / 0.076098 | 36.879446 / -1.220554 / 0.049858 |
| ball4（对应姿态4/5） | 313441 | 36.789304 / -1.310696 / 0.068441 | 37.180941 / -0.919059 / 0.037304 |
| ball6（对应姿态6/7） | 302931 | 36.980286 / -1.119714 / 0.075673 | 37.206514 / -0.893486 / 0.039465 |

结论：三种姿态的连续映射均同时改善球径绝对误差和球面RMSE，但仍存在直径负偏差。尺寸偏小在原映射中已经存在，本次不支持退回原映射解决尺寸问题。后续应优先核查共有的标定深度参照、相机几何和相位系统偏差；现有棋盘位姿2.48～10.02像素重投影误差值得优先检查。尚未据此确定根因，也没有执行重新标定或额外试验。

输出：`applications/PST16_CyclicGC/matlab/results/ball_mapping_comparison_20261105/`；完整说明为该目录`README.md`，CSV/JSON记录六条拟合。每组`cloud.ply`/`cloud_continuous.ply`为完整点云；`cloud_pixelwise_common.ply`/`cloud_continuous_common.ply`为本次同像素配对的球体点云，适合公平观察对比。日志位于上级`ball_mapping_comparison_20261105.log`。

新增脚本：`matlab/build/depth_validation/compare_ball_depth_mappings.m`和`verify_ball_mapping_comparison.py`（相对PST16_CyclicGC）。MATLAB运行成功；Python独立复核三对像素/顺序及六份点云的球径误差、RMSE和分位数通过，容差1e-8；新生成连续映射完整PLY与原结果三份均SHA256一致；53份原图/已有PLY/标定/模型输入哈希未改变。新目录中大型可再生MAT中间文件已清理，剩余0份。正式精度报告仍保留此前各类最优三组，本轮没有修改其数值或默认重建流程。未运行硬件或C++编译，按既有Git禁令未执行Git检查、提交或推送。

## 2026-11-05 最新进度：精度报告各类保留最优3组

按用户要求，第9节已从完整19组检测结果中为球、平面板、立方体各保留3组；原第1～8节历史报告不变。筛选及汇总直接使用已验证CSV，未重新拟合。

- 球按绝对直径误差升序：ball6、ball7、ball4。平均直径37.198355mm，平均误差-0.901645mm，最大绝对误差0.919247mm，平均球面RMSE 0.038957mm。
- 板按平面RMSE升序：board5、board6、board1。平均RMSE 0.315677mm，最大0.317624mm。
- 立方体按每组最大正交误差升序：cube2、cube1、cube4。三面一致性与正交性使用同一组选取；9面平均RMSE 0.083052mm，最大正交误差均值0.959164°、入选最大1.077295°。

`applications/几何精度报告.md`与结果目录内的`geometry_accuracy_report_section.md`已同步为入选版，选取规则及全部入选汇总均已标注。完整19组PLY、CSV、MAT和原`geometry_summary.json`保留；JSON仍为19组总体统计，不应与入选9组汇总混用。点云根目录仍为`applications/PST16_CyclicGC/matlab/results/geometry_accuracy_20261104/`，各组文件为`<类型>/<组名>/cloud_continuous.ply`。

检查已通过：各结果表仅含正确入选的3组，点数表仅含9组，汇总从完整精度CSV重新计算，原第1～8节内容保持不变，9份入选PLY路径均存在。本轮仅文档调整，未编译或运行硬件；沿用Git禁令，未执行Git检查、提交或推送。下方为此前完整19组分析记录。

## 2026-11-05 最新进度：19组PST16标准件精度检测完成

用户已明确恢复任务：“开始分析现有19组点云并追加精度报告”。此前2026-11-04的精度检测暂停已解除；本轮已完成检测与报告追加，没有继续修改重建或配准算法。

- 已完成：19/19组本体分割与几何检测（板6、球7、立方体6），立方体18/18个面完成拟合。
- 输入沿用`applications/PST16_CyclicGC/matlab/results/geometry_accuracy_20261104/`下的19份`cloud_continuous.ply`，没有重新重建、补点、平滑或运行多视角加权融合。
- 分割按逐组White.bmp固定ROI：板/立方体为内缩多边形，球为内缩椭圆；排除球夹具、立方体支架及背景。球径和三面角度没有约束到标称值。已检查全部19组原图叠加；cube5/6的窄侧面ROI经检查修正后完成最终复算。
- 拟合沿用原报告参数与旧MATLAB辅助函数：球代数初值＋Tukey＋4σ MAD；板SVD＋max(4σ,0.5mm)；立方体最多25万点、800次RANSAC、0.6mm阈值顺序提取三面再鲁棒SVD。球/板模型确定性采样上限50万点，残差统计用过滤后全部本体点。
- `applications/几何精度报告.md`已在原第1～8节后追加第9节“PST16：16帧19组标准件检测（2026-11-05追加）”；原报告7549字节内容逐字节保留。

本批主要结果：

| 指标 | 结果 |
|---|---:|
| 球体平均拟合直径 | 37.059292 mm |
| 球体相对38.1mm的平均有符号误差 | -1.040708 mm |
| 球体最大绝对直径误差 | 1.221719 mm |
| 球体平均拟合RMSE | 0.043341 mm |
| 平面板平均/最大RMSE | 0.333552 / 0.369097 mm |
| 立方体18面平均/最大RMSE | 0.080367 / 0.137569 mm |
| 立方体每组最大正交误差的均值/总体最大值 | 1.125659° / 1.399355° |

球体7组均未达到直径1/1000参考限0.0381mm。低球面拟合RMSE不代表尺寸准确；直径偏小的具体原因未在本轮确定。cube5/6第三面约1万采样内点，不能以其低RMSE代表完整表面精度。旧报告为不同批次/工况，不能直接据数值比较断言算法改善或退化。原采集元数据中球/立方体13组均有alignment_warning=1，本轮保留记录，未重新采集或独立验收投影同步。

分析入口：`applications/PST16_CyclicGC/matlab/build/depth_validation/analyze_standard_objects.m`。
独立复核：同目录`verify_standard_objects.py`。
结果均在上述输入根目录，包括四份逐组/逐面CSV、`geometry_summary.json`、`geometry_analysis_results.mat`、`analysis_audit.csv`、`analysis_roi.json`、`analysis_camera.json`、`capture_metadata.json`、三类`*_analysis_overview.png`及`analysis_diagnostics/`掩膜/三面标签/原图叠加。

验证：现有MATLAB完整分析最终运行成功（`analysis_20261105.log`）。Python/NumPy独立读取RGB PLY并按拟合掩膜复算点数、残差分位数/RMSE/峰谷值、球径误差及法向夹角，19组与18个面全部通过，绝对容差1e-8，记录在`analysis_verification.json`。19份输入PLY的SHA256均未改变，原报告前缀哈希未改变。该验证不等于标准件真值或硬件精度验收。本轮未编译C++，未操作硬件。

本轮仅新增分析/复核脚本及统计资料、追加精度报告、更新本进度。原照片、点云与有效标定均保留，没有生成重复点云或大型重建中间数组。沿用此前明确的Git禁令，没有Git检查、提交、推送或合并；需用户明确下令才操作Git。本项检测任务已完成，没有遗留的待运行拟合或待追加报告。

## 2026-11-04 最新交接：PST16标准件精度检测（用户要求暂停）

**当前状态：暂停。用户原话“停嗷，先不做了，更新一下progess，我让另一个会话交接一下”。本轮仅更新交接，不继续精度检测。**

检查停止状态时，已启动的19组MATLAB批量重建已经全部自然完成；按命令行匹配`reconstruct_standard_objects`检查，没有残留的本任务MATLAB进程。不能把界面中断等同于此前批处理被终止。

### 本轮有效约束（优先于下方旧历史）

- 用户禁止任何Git操作，只有其明确下令提交/推送/合并时才做；本轮没有执行Git操作。下方历史章节中的Git检查/自动提交步骤不是当前授权。
- 用户要求“不要做多余的事，少一点防御性的措施”。直接完成需要的处理，不擅自增加试验或审批流程。
- 用户要求跑完清理磁盘；保留原始照片、有效标定和当前有效结果，减少重复中间文件。
- 不要在未获用户恢复指令前自动继续本节暂停的精度检测。

### 最新任务与已完成状态

用户要求对`applications/PST16_CyclicGC/image_saved/static_objects`里的board、ball、cube全部原图重建并检测，**把结果追加到`applications/几何精度报告.md`，按该文档的规则检测**。

数据实际为19组，全部16帧、`gray_bits=5`、`frame_order=grouped`、4096×3000、曝光60000us：

- `board/board1/group0`～`board6/group0`，6组，LED 400mA。
- `ball/ball1/group0`～`ball7/group0`，7组，LED 390mA。
- `cube/cube1/group0`～`cube6/group0`，6组；cube1/2为390mA，cube3～6为500mA。

**已完成：19/19组当前16帧单视角重建；未完成：标准件分割、几何拟合、精度统计、报告追加。**

结果根目录：`applications/PST16_CyclicGC/matlab/results/geometry_accuracy_20261104/`。
各组路径例如`board/board1/cloud_continuous.ply`、`ball/ball1/cloud_continuous.ply`、`cube/cube1/cloud_continuous.ply`。
已核对19份非空PLY、19份`reconstruction_stats.mat`存在；每组还有有效/恢复掩膜PNG。
重建后已清除各组可再生成的大型`reconstruction_results.mat`、`continuous_mapping.mat`，结果目录内这两种中间文件剩余0份。

批处理脚本：`applications/PST16_CyclicGC/matlab/build/depth_validation/reconstruct_standard_objects.m`。
完整日志：同目录`reconstruct_standard_objects.log`，末尾为`[Standards] All 19 groups reconstructed`。
脚本复用`reconstruct_t16_group`和`reconstruct_once`，16帧、连续映射及既有相位恢复；关闭额外表面平滑、纯插值预览和重复原始PLY导出。没有使用下面的多视角加权表面融合实验。
批处理对已有`cloud_continuous.ply`会复用；目前无需重新跑重建，直接分析现有点云即可。

**`applications/几何精度报告.md`尚未改动，最后修改时间仍为2026-10-14，大小7549字节。不要宣称已经追加检测结果。**

### 恢复后应继续的工作

1. 读取上述19组PLY，按对象提取待测本体；原图球旁有夹具、立方体下有支架，不能把夹具/背景当作标准件拟合。平面板基本覆盖画面。缩略图参考`applications/PST16_CyclicGC/matlab/build/depth_validation/standard_objects_overview.png`。具体分割尚未实现，不要把设想当成完成结果。
2. 按现有报告规则：球标称直径38.1mm，代数初值＋Tukey迭代，4σ MAD过滤再拟合；平面SVD＋`max(4σ,0.5mm)`过滤；立方体最多25万点、800次RANSAC、0.6mm阈值顺序取三个面、再鲁棒SVD，计算三对法向夹角和正交误差。球/板确定性采样上限50万点。
3. 可参考旧程序：`applications/reconstruction_matlab/reconstruction_results/static_results/ball/analyze_ball_precision.m`、`board/analyze_board_planarity.m`、`cube/analyze_cube_geometry.m`。它们的旧PLY读取器只按XYZ连续读取，**不能直接读本次带RGB的PLY**；应使用MATLAB `pcread`或已支持XYZ/RGB的Python读取器，保留原拟合规则。
4. 保存逐组CSV/统计结果，并在`applications/几何精度报告.md`末尾新增本次T16、16帧19组章节，保留原报告内容；标明当前单视角连续映射及恢复流程，不把拟合离散度等同于绝对尺寸误差。

本轮尚未写新的精度分析程序，也未启动上述旧分析程序。没有给这19组做14帧子集对照，不要额外扩大任务。

### results清理已完成

已按用户要求清理`applications/PST16_CyclicGC/matlab/results`里的54个旧解相位、旧重建和试验目录，释放约**4.008GiB**。
删除清单：`applications/PST16_CyclicGC/matlab/results/cleanup_20261104.json`。
原图`image_saved`、标定`depth_results`、当前14/16帧拼接及加权实验、最新单视角对照均保留。
旧试验脚本中部分硬编码历史输出路径已随清理失效；它们不影响当前重建入口，不要为清理任务重新生成旧试验。
保留的单视角基准包括`recon_20261104_150529_872`、`181339_410`、`183425_591`、`183449_964`（完整目录名均带`recon_20261104_`前缀）。

### 此前已完成的14/16帧扫描结果，交接时保留

- 16帧曾因实际烧录顺序与旧采集命名顺序不同而失败。当前标准顺序为Black、White、GC1～GC5、GC1_inv～GC5_inv、PS1～PS4；采集默认`--frame-order grouped`，旧末尾追加顺序可显式用`append`。
- 已拍错名的16帧数据通过硬链接校正：单视角`static_objects/david16_trial/group0_order_fixed`，24组`rotary_objects/david16_trial_order_fixed`。链接共享原数据，重拍应使用新目录，避免覆盖链接源文件。
- 单视角修正输出：`matlab/results/recon_20261104_183425_591/cloud_continuous.ply`，559834点；同组14种图案子集为`recon_20261104_183449_964`，553334点。
- 14帧24组重建缓存：`matlab/results/multiview14_20261104_185807_299`；最终配准/融合在`matlab/results/stitch14_20261104_185807_299`。
- 16帧24组完整结果：`matlab/results/multiview16_20261104_185807_299`。
- 两套均24/24配准、首尾9/9检查通过。普通合并点数14/16分别578054/543458；跨方位验证融合`fusion/fusion_supported.ply`分别473061/474645点；未知/冲突点另存。
- 选中配准RMSE中位数14/16为0.1590/0.1556mm；不是标准件绝对精度。报告为`matlab/results/stitch_comparison_20261104_185807_299.md`及JSON。
- C++ `applications/reconstruction_cpp/ICP_reconstruction.cpp`已修复MATLAB带RGB PLY的读取，以及关闭大型诊断时仍保存融合所需位姿。Windows Release编译、配准/失败恢复测试通过，真实24组流程已运行成功。
- 当前MATLAB多视角入口`multiview_once.m`/`run_t16_multiview.m`，参数在顶层；主重建`reconstruct_once.m`/`decode_t16_cyclic.m`，使用`depth_results/calibration_20261103_170820_289/depth_calibration_t16_cyclic.mat`和`depth_results/continuous_mapping/continuous_model_s9_q1.mat`。

### 脸颊接缝的新融合实验（只对16帧做过，非默认流程）

实验目录：`matlab/results/multiview16_20261104_185807_299/surface_weighted`。
优先对照`cloud_surface_weighted_dense.ply`（与原验证融合相同474645点）；另有0.2mm体素紧凑版`cloud_surface_weighted.ply`（218353点），不能把点数减少直接当作质量提高。
入口：`matlab/build/depth_validation/weighted_surface_fusion.py`，辅助模拟检查、留出检查、同尺度预览脚本也在同目录。参数在顶部及Options，尚未接入MATLAB默认入口/GUI。
方法保持原位姿，以相移质量、观察角、法线一致性及不同PAN方位加权，只沿法线调整；每步0.15mm、总位移0.4mm，至少两个方位支持，单方位/缺测冻结，相反法线薄面分离。
模拟平面、球面、薄面、缺测及相机数值投影往返检查通过。真实位移中位数0.065mm。脸颊9个留出视角P90间隙均下降，九组P90中位数0.22554→0.16653mm；鼻部、嘴部部分中位数变差，不能声称全面提高精度。留出候选点仍来自旧融合，亦非标准件真值验证。
细节见该实验目录README.md、validation.json、surface_summary.json、cheek_same_scale_comparison.png。

所有新照片/点云/报告及源码修改均保留本地，未进行Git检查、提交、推送或合并。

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

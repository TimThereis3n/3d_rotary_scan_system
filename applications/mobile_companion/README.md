# 扫描伴侣 Android / Jetson 首版

现有结构光系统的独立手机入口。Android 原生 Kotlin 界面、OpenGL ES 3.0 点云/网格查看，Jetson 侧以 Python 发布已完成的结果。不依赖手机 Google Play 服务，不改变现有重建、ICP、位姿、融合默认或 Qt GUI。

首轮用户设备基线：红米 K70、Android16。最低 Android8.0（API26），当前编译/目标 API36。本目录独立构建，不加入顶层 CMake。

## 当前能力

- Jetson / Linux / Windows 手动发布完成的 PLY/STL 为固定版本快照，生成有界轻量预览；不扫描整个磁盘或自动公开任意结果目录。
- HTTPS、从可信配对文件获得的 SHA256 证书指纹校验、访问密钥；手机端配对信息使用 Android Keystore 加密存储。支持二维码、配对文件导入或手动填写。
- 已发布模型列表；完整原件与预览分别下载；Range/If-Range 续传、大小及 SHA256 核验、暂停、失败后重试。
- 本机离线模型库、名称/备注、真实几何缩略图、PLY/STL 本地导入；删除手机副本不删除 Jetson 数据。
- 点云/网格旋转、双指缩放与平移、标准视角、颜色/单色、点大小、网格线框、坐标轴、视图截图分享、只读原件分享。
- 自带程序生成的曲面演示，无扫描数据也可体验查看器。演示明确标注为合成数据。

暂未实现自动局域网发现、自动接入现有 GUI 的发布按钮、扫描实时点云流、远程扫描控制、手机测量、3MF/GLB 导出、切片、直接打印和 iOS。当前打印机只确定拓竹品牌，具体型号不作为本阶段条件。

下载应保持 App 在前台；切到其他页面不会中断，但 Android 回收进程后队列不会自行重启。重新配对/刷新后选择同一版本下载可续传 `.part`。已完成模型和备注跨重启保留。传输页记录目前是进程内状态。

## 安装手机端

构建后的 APK：`app/build/outputs/apk/debug/app-debug.apk`。首版为开发测试签名，允许用户手动侧载；不是应用商店发行包。分发 APK 前确认文件 SHA256，升级应保留同一个本地测试签名。

将 APK 复制到红米 K70，在系统文件管理器打开并按系统提示安装。此版本仅需要网络权限；选择扫码时才请求相机权限，不需要相册全盘或存储全盘权限。安装后可先“体验三维”或导入 PLY/STL，再连接工作站。

没有默认设备地址、默认访问密钥、内置账户或云端上传。手机和 Jetson 应在可互通的局域网；来宾 Wi-Fi/AP 隔离可能阻断设备连接。

## Jetson 发布服务

在 Jetson 放置本目录的 `service/`，使用现有 Python3.10+、OpenSSL；基础服务无第三方 Python 依赖。以下命令从本模块根目录执行，`build/model-store` 是新建的私有本地目录，不要放到公共共享目录，也不要上传 Git。

```bash
python3 service/scan_service.py --store build/model-store init
python3 service/scan_service.py --store build/model-store publish /path/to/completed_cloud.ply --name '大卫普通合并' --result-type merged --completed
python3 service/scan_service.py --store build/model-store publish /path/to/completed_mesh.stl --name '大卫网格' --result-type mesh --completed
python3 service/scan_service.py --store build/model-store pairing --address https://JETSON_LAN_IP:8443
python3 service/scan_service.py --store build/model-store serve --bind 0.0.0.0 --port 8443
```

把 `JETSON_LAN_IP` 换为手机可访问的当前局域网 IP；`0.0.0.0` 是服务监听地址，不能填写到手机配对地址。防火墙仅向可信局域网开放所选端口。默认不传 `--bind` 只监听本机；当前不配置自启动或改系统防火墙。

`--completed` 是操作者明确确认结果已经完成的前提。服务会检查复制前后的源文件状态及副本哈希，但它不读取扫描计划或代替重建成功判定。原结果不被移动或覆盖；发布目录保存独立副本和预览，需预留相应存储。同一内容和结果类型重复发布复用原版本，名称不自动覆盖；变化后的内容生成新版本。

手机“设备 → 导入 .scanpair 配对文件”，选择本地生成的 `build/model-store/device.scanpair`；也可在“粘贴配对信息”输入其 JSON，或手动填写地址、device_id、fingerprint、token。只通过可信方式传递，配对文件相当于该服务的下载凭据。不要将其截图、贴进日志或发送到在线二维码网站。

可选本地二维码：在独立虚拟环境安装 `service/requirements-qr.txt` 后重新执行 `pairing`，会额外生成本地 `pairing.png`。用手机扫码并核对设备地址/指纹即可；不需要 Google Play。二维码可被任何拿到它的人使用，因此按配对文件同样保管。

撤销所有旧配对：

```bash
python3 service/scan_service.py --store build/model-store rotate-token
python3 service/scan_service.py --store build/model-store pairing --address https://JETSON_LAN_IP:8443
```

运行中的服务每个新请求都会读取新凭据，无需重启。已经开始发送的单个文件请求不会被强制切断；下一次请求会拒绝旧密钥。当前为设备共享的一组配对凭据，尚无逐手机独立授权列表。证书变化时应从可信来源重新配对，App 不会跳过证书验证。

## 格式与尺寸

服务和 App 支持项目实际使用的 ASCII / 二进制大小端 PLY（XYZ，及可选 RGB；三角形面），ASCII / 二进制 STL。PLY 顶点必须先于可选面元素，暂不支持其他元素、顶点列表属性或多边形面。无效、缺字段、越界面索引、非有限坐标会被拒绝。当前每个原件上限512 MiB、PLY500万顶点/300万面；STL最多约166万三角形，不保证上限规模的手机加载性能。

源数据按毫米解释；导入外部 STL 时需自行确认原建模单位。显示会居中、缩放和调整相机朝向，但源文件与毫米坐标不变。点云显示预算20万顶点；发布预览最多15万展开顶点。网格默认下载原件并完整显示所有三角形，PLY采用共享顶点和索引，完整显示上限100万顶点/100万面，STL上限30万面；超预算会明确提示先在桌面简化，不静默丢弃三角形。SCN网格预览属于不连续抽样，仅作轻量浏览并明确标注；不能代替完整表面。保存原件/分享不会从显示缓冲区重新生成文件。

不承诺封闭网格已经可打印。首版不补洞或切片，生成网格、打印尺寸、朝向、支撑和耗材仍按现有桌面工作流处理。

## Windows 构建

Android Studio 可直接打开本模块，使用 JDK17+。命令行脚本固定 Gradle8.13、AGP8.13.2、Kotlin2.2.21，使用已有 JDK，不自动安装 Java；新 SDK/Gradle/缓存放本模块 `build/`。

```powershell
./scripts/build.ps1 -JavaHome $env:JAVA_HOME -Bootstrap
./scripts/build.ps1 -JavaHome $env:JAVA_HOME
./scripts/build.ps1 -JavaHome $env:JAVA_HOME -Tasks @('assembleDebugAndroidTest')
```

首次 `-Bootstrap` 需要从官方站点下载并接受 Android SDK 许可；下载归档校验 SHA256。后续正常构建不必再次 Bootstrap。已有 `ANDROID_HOME` 时复用它，否则使用 `build/toolchain/sdk`。脚本读取既有环境/系统代理供 Gradle 使用，不修改系统设置；带身份验证代理应在私有 Gradle 配置设置，不能写入源码。默认执行 debug APK、9项 JVM 格式回归和 Android Lint。测试签名由 Android 工具生成，留本地，不纳入 Git。

## 测试与验收

```bash
SCAN_OPENSSL=openssl python3 -m unittest discover -s service -p 'test_*.py' -v
```

Python测试包括真实本机 TLS 服务、未配对拒绝、路径限制、10次全量哈希核验、3个续传偏移、失效范围、凭据撤销、源变化时不发布、源哈希保留、PLY/STL及预览格式。JVM测试覆盖单位/坐标、RGB、大端、面索引、STL二进制歧义、截断及20万点显示预算。

`CompanionInstrumentedTest` 在 Android16 专用模拟器上测试客户端配对/证书与身份拒绝、真实点云/网格下载及续传、哈希、离线库、只读分享、真实 OpenGL 像素、重建 Activity 和二维码编解码。准备本地测试服务见 `scripts/prepare_validation.py --help`；测试配对文件使用 `https://10.0.2.2:8443`，服务本机监听。通过仪器测试参数 `pairingBase64` 传入本地配对文件的 Base64，不把它保存到源码或输出日志。测试包含删除模拟器内测试副本以验证续传，勿对用户实际安装执行仪器测试。

实际执行结果、APK哈希、截图与日志以根目录 `PROJECT_PROGRESS.md` 最新记录及本地 `build/` 为准。模拟器验证不代表红米 K70 的相机扫码、局域网、帧率、温升或 Jetson 实机部署已经通过。立项中的3秒/30 FPS等仍是待真机验证的目标。

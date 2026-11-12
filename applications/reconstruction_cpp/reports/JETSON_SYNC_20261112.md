# Jetson 桌面同步与手机点云发布（2026-11-12）

已部署最新 Windows 共用 GUI、T16 CPU 并行和 ICP 停止修复，并新增独立移动模型发布服务。红米 K70 用户已确认扫码后下载并旋转查看点云。T16 CUDA 是随后新增任务，本报告描述开始 CUDA 开发前的已验证基线。

## 部署与回退

- 源码基线 `0c66690c0d85978a8b14499d37b7ba903d305e01`，另补 Linux 在线启动器的协作停止检查及清理测试的部署覆盖。
- Jetson Orin NX，aarch64，Ubuntu 22.04.5，CUDA 12.6；本次 LAN 地址 `192.168.1.109`，Tailscale 地址沿用既有记录。使用已保存主机密钥严格校验，没有关闭校验或修改全局 SSH 配置。
- GUI 入口仍为 `~/3drr-arm64-validation/gui/run-gui.sh`；后端更新到该 GUI 实际调用的 `applications/reconstruction_cpp/build/ICP_reconstruction`，在线启动器同样更新实际调用路径。
- 更新前备份 `~/3drr-arm64-validation/sync_20261112/backup_before_deploy/`，包含旧程序、测试、启动文件和 GUI 设置。新后端在该任务目录独立原生构建，保留 `RECONSTRUCTION_ENABLE_CUDA=ON`、架构 87 及原 T40 CUDA 测试；GUI 用既有 Qt 6.5.3 交叉工具链构建。
- `deploy-gui --gui-only` 保留私有 Qt/Pylon/Cypress 和原生后端，随后单独安装已测试的新原生后端与 Linux 在线启动器。运行库、Qt 插件及 T16 标定哈希核验不变；未覆盖数据、旧标定或实验结果。
- 回退可按备份相对路径恢复程序及设置；发布服务独立停止即可，不影响扫描数据。不执行破坏性 Git 清理。

同步后、T16 CUDA 开发前的关键 SHA256：

| 文件 | SHA256 |
| --- | --- |
| GUI | `c4c17ddbee3740d66a881fcb46e89cafa7ec565860f6508202857ff5b0ae5d88` |
| CUDA 兼容后端（T16 此时仍 CPU） | `4b22fb763aa17236ed1ae1840738c3e889738f3ad857e412977c6e9dd1f2c202` |
| Linux online_scan | `5c528de22af652bd2b796468229ab8b3ba26f56cbed70f0fe39d666bb4639943` |

## 验证结果

| 验证 | 实际结果 |
| --- | --- |
| 部署脚本主机回归 | 7/7；包含缺失清理测试时部署前失败，保留原缺失硬件测试的保护 |
| Jetson 原生后端 CTest | 4/4，含旧 T40 CUDA 等价性、ICP、队列和恢复 |
| GUI 无硬件测试 | 9/9，新增 cloud_cleanup_test 进入构建架构核验、部署和执行清单 |
| 原生 X11/OpenGL | 点云与手动对齐渲染测试、主窗口 smoke、真实球/板拟合截图及 CSV 通过 |
| 旧 David16 三组完整回放 | 前后 20 份相位/深度/证据/点云文件 SHA256 相同；全局/相对位姿、参考组和点数一致，最终 95,984 点 |
| 显式停止 | 活动 ICP 1.21866 秒；重建队列已结束后 0.03191 秒；在线父子进程链 0.16418 秒，未发布下一组、不继续最终融合 |
| 手机服务 | 板端 16/16 测试；跨 LAN 固定证书身份、401 拒绝未配对、错误指纹拒绝、下载 SHA256、三处续传、范围错误拒绝、预览与原件包围盒一致 |
| 红米 K70 | 用户明确确认“已下载并能旋转查看点云”；未独立测量真机帧率/温升或离线重开 |

本机板端一次相邻三组回放观察为旧版 24.08770 秒、新版 15.01292 秒，包含启动、验证导出和融合；仅为一致性回放期间的计时，不作为多轮性能基准或整圈提速承诺。真实球 305,207 点，球面 RMSE 0.04017 mm、直径 38.06702 mm；平板 1,384,795 点，平面 RMSE 0.26244 mm。这里是旧点云拟合验证，不是新硬件绝对精度验收。

## 手机发布入口

独立目录 `~/scan-companion-service/ScanCompanion-Service/`；私有状态在 `~/.local/share/scan-companion/`，身份和证书由板端新建，未从 Windows 拷贝默认凭据。服务当前手动启动，绑定 Jetson LAN 的 8443 端口，没有新增公网转发或自启动。

发布完成模型：

```bash
cd ~/scan-companion-service/ScanCompanion-Service
./publish-completed.sh /absolute/path/completed.ply --name '扫描结果' --result-type cleaned --completed
./start-service.sh
```

服务已经运行时不重复启动。第二条是后续需要手动重启时的入口；它读取私有配对文件中的绑定地址。DHCP 地址改变后重新生成配对地址并重启服务，手机重新导入；不把配对文件、二维码或密钥提交到 Git。当前服务发布的是旧数据完整 merged 快照，166,071 点、1,992,972 字节；手机原件 SHA256 `81f651dbfe0d0a6c052673d745bfce89f0e5e2ef041c92d07c11b9eaf4801690`，源文件哈希不变。

GUI 自动发布、服务自启动与发现仍未开发；当前手动发布完整模型。支持的网格发布代码已同步，但本轮手机实机确认仅为点云。没有新采集、投影、旋转或打印。

本地证据：`applications/reconstruction_gui/build/jetson_sync_20261112/`；板端证据：`~/3drr-arm64-validation/sync_20261112/`。配对凭据与实验数据不进入 Git。

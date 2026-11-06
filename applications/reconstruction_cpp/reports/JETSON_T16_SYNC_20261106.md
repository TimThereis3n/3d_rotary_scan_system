# Jetson T16同步与Windows一致性验证（2026-11-06）

Jetson已同步当前Windows的16像素周期、16帧T16流程，包括GUI默认标定、单组采集/重建、多视角采集、离线重建、在线队列、增量配准、普通merged和可选visibility。用户明确授权同步完成后更新Git；此前只读Git限制在本轮由该指令替代。

## 连接、部署与回退

局域网192.168.1.107和Tailscale100.66.244.122均验证SSH可达，架构aarch64，用户timthereis。新地址使用与历史192.168.1.106相同的已保存主机密钥验证；没有关闭主机校验、修改网络设置或写入密码/密钥。

继续使用Jetson现有桌面启动器：`~/3drr-arm64-validation/gui/run-gui.sh`。新版GUI已在当前X11图形会话启动并确认映射窗口，未连接相机、启动投影或发送运动命令。

覆盖前已备份旧GUI、后端、测试和界面设置：`~/3drr-arm64-validation/t16_20261106/backup_before_deploy/`。新标定独立放在GUI目录下`applications/PST16_CyclicGC/matlab/depth_results/calibration_measured_20261105/`，旧标定和旧实验结果保留。私有Qt6.5.3/Pylon/Cypress库没有替换。

GUI采用已有WSL/Qt6.5.3 ARM64交叉工具链；后端另外在Jetson原生构建，启用原有T40 CUDA12.6并通过CUDA测试。**T16当前仍使用CPU，与Windows一致，未宣称T16已有CUDA加速。** 原T40独立CLI及其CUDA能力保留。

## 本次实现

- T16核心算法共享Windows/Linux源码；Windows继续bcrypt，Linux使用已有OpenSSL EVP计算标定SHA256。Linux该源文件关闭浮点乘加融合，保持参考数值规则。
- Linux GUI使用与Windows相同的16帧grouped配置、新标定及native_runtime.yml、局部体素0、统计滤波关闭、ICP0.75mm。Linux迁移键独立，保留串口配置及其他界面设置。
- Linux online_scan下传pattern-set、16帧采集/完成标记与可选visibility；默认仍为普通merged。visibility额外输出无颜色三类点云，不替换merged。
- 首尾检查复用原有double精确近邻接口，解决Linux OpenCV/external FLANN头冲突；没有改ICP优化、源/目标方向或位姿累积规则。
- ARM64构建、部署、验证脚本纳入capture_once，主机模拟部署测试覆盖其路径和失败保护。

## 实际验证

证据在Windows `applications/reconstruction_gui/build/jetson_t16_sync_20261106/`及Jetson `~/3drr-arm64-validation/t16_20261106/`。所有实际重建均为既有照片离线回放。

| 检查 | 结果 |
|---|---|
| WSL ARM64 GUI、采集、在线及后端构建 | 通过 |
| 板端原生CUDA后端构建/CTest | 4/4，通过原T40 CPU/CUDA等价性、队列、配准和恢复 |
| 板端GUI/数据测试 | 8项通过；全部后端及Qt插件无缺失动态依赖 |
| 板端采集CLI参数/数据保护 | 8项通过 |
| 板端14/16/18帧、24姿态计划与错误参数dry-run | 通过，无硬件操作 |
| 真实X11/OpenGL点云预览 | 通过，保存应用渲染截图 |
| Windows回归 | GUI10/10、后端3/3、capture CLI1/1 |
| 主机部署脚本回归及shell语法 | 6/6通过，修改脚本bash -n通过 |

Jetson实际回放group_001～004的在线采集生产/消费流程，完成4/4重建和配准、首尾3/3检查及额外visibility，再独立重建另一方位group_013。五组与Windows原始参考逐值核对：

| 组 | 点数 | 深度最大差(mm) | XYZ最大差(mm) | 有效掩膜/直接证据 |
|---|---:|---:|---:|---|
| group_001 | 559310 | 0 | 0 | 完全一致 |
| group_002 | 603107 | 0 | 0 | 完全一致 |
| group_003 | 515027 | 0 | 0 | 完全一致 |
| group_004 | 615115 | 0 | 0 | 完全一致 |
| group_013 | 569176 | 0 | 0 | 完全一致 |

四组全局位姿跨平台最大数值差6.229754490050254e-10，位姿正交、方向及参考链组合验证通过；全部visibility逐点分类完全一致。最终空间体素输出存在浮点舍入差，不能称所有输出文件逐字节相同：

| 输出 | Windows/Jetson点数 | XYZ最大差(mm) |
|---|---:|---:|
| merged | 166071 / 166071 | 0.000003814697265625 |
| supported | 82800 / 82800 | 0.000000476837158203125 |
| unverified | 95330 / 95330 | 0.0000019073486328125 |
| conflicting | 93 / 93 | 0 |

独立核验脚本`verify_t16_platform_output.py`检查深度、XYZ、掩膜、证据、刚体位姿链和分类计数，报告`numeric_verification.json`；最终输出对照为`multiview_platform_comparison.json`。上述误差是一致性检查，不是物体绝对测量精度。

实际部署指纹：GUI `0d267abfaf99328f12e50ac02c6fc7777a80ec50e99af134c3304a2f958d3f24`；后端 `2e6f8cc39fa0146ab86c00eabdefd34f3cc62b222b86fd948d8286331cbc7e57`。标定哈希`80f40f32b911af0fcd8b7f201ecba1bd63f2279f63d8e1d935479451453059f9`，与Windows一致。其余文件见`deployed_sha256.txt`。

未执行新的实机采集、投影、旋转或标准件精度检测；本次没有在Jetson重跑全部24组解码。此前Windows24组与MATLAB的完整对照记录保留，当前ARM64实际抽验为5组及4组多视角流程。

## Git范围

提交Windows已验证T16、共享原生算法、Linux接线、配套MATLAB参考源码与相关平台/精度说明；旧实验入口由新模块替代。只使用明确路径暂存。照片、点云、标定MAT/YAML、SDK、运行库、编译输出及与本轮无关的未跟踪诊断文件留在本地，不进入Git。

目标为已确认的个人分支`codex/platform-entries-and-scan-diagnostics`，远程为本项目GitHub。提交与推送结果在任务结束消息中报告；不自动合并PR或推送main/master。

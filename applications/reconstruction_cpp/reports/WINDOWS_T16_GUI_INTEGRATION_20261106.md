# Windows GUI T16集成（2026-11-06）

Windows GUI已从旧T40切换到16像素周期、16帧的五位半周期Gray版本，与此前David实测验证使用的流程一致。Jetson的界面默认值、旧解码/CUDA路径、启动器和部署文件不变，本轮未构建或部署Jetson。

## 用户入口

继续使用现有`Structured Light 3D Scanner`快捷方式，其目标为`applications/reconstruction_gui/build/Release/reconstruction_gui.exe`。不使用`releases/3DScanner-T40-Windows-x64.zip`中的旧程序，旧发布包没有覆盖。

| GUI任务 | Windows新入口与行为 |
|---|---|
| 单组结构光采集 | `PST16_CyclicGC/cpp/build/Release/capture_once.exe`；5位Gray、16帧grouped、`group_1`命名 |
| 单组已有图片重建 | 原生C++ T16解码、深度映射、缺口恢复、反投影 |
| 单视角采集与重建 | 新16帧采集后执行原生T16重建，保留/临时原图规则不变 |
| 24组旋转采集 | `rotary_scan --pattern-set t16-gc5 --frames 16 --frame-order grouped` |
| 投影与运动演示 | 同一16帧图案配置，保留原动作计划 |
| 已有多视角重建 | 原生T16逐组重建、现有ICP与最终merged，首尾方位一致性检查 |
| 360°并行采集重建 | Windows `online_scan`下传16帧配置；完成标记、生产/消费队列、第三组后增量ICP及最终合并继续工作 |

所有图案与命名必须匹配设备当前烧录的grouped 16帧顺序。原图不能通过改帧数转换为另一种图案。旧T40目录的GC6标记会被拒绝；明确的grouped/append相移错位也会停止，不把错误点云作为有效结果。

## 标定、默认参数与结果

Windows GUI默认使用：

- `applications/PST16_CyclicGC/matlab/depth_results/calibration_measured_20261105/depth_calibration_t16_cyclic.mat`
- 同目录`continuous_mapping/native_runtime.yml`：包含相同相机double内参/畸变、连续模型、棋盘平面和标定SHA256。

运行时校验YAML中的标定SHA256，拒绝错配。YAML由`PST16_CyclicGC/matlab/export_t16_runtime.m`从对应新标定和s9/q1模型一次导出；修改标定或模型后应另导出配套文件，不能直接套旧YAML。GUI重建本身不启动MATLAB，也不需要Python科学环境。

首次加载旧设置时迁移标定对、曝光、电流和与新流程不一致的后处理默认值，其他界面设置保留。空的历史标定路径会恢复为T16配套路径，迁移后的非空路径写入设置，避免点击“加载界面设置”再次变空。

默认曝光60000μs、LED每路390mA；局部体素0mm（不降采样），统计离群滤波关闭；ICP体素0.75mm、最小重叠0.65、最大独立RMSE 0.5mm，自动配准模式按现有计划使用free ICP，最终体素0.2mm。用户可在原参数页调整这些可配置项。

默认发布普通`rotary_icp_merged.ply`，保留完整性和细节。参数页新增“额外导出多视角一致性筛选点云”，默认关闭；打开后在同一结果根目录`fusion/`另存supported、unverified、conflicting三类点云，**均为无RGB版本**，不替换merged。筛选可能导致缺失，未知点单独保留，不直接视为错误。

## 原生重建与坐标约定

新模块`t16_reconstruction.cpp/.h`仅在WIN32构建，保留原T40/CUDA实现。移植了四步相移与光学质量门限、五位半周期唯一周期号判断、逐像素唯一循环分支、标定窄缝恢复、双侧相位恢复、连续s9/q1映射、水平/垂直短缝恢复、二维多尺度曲面恢复、强Gray复验及八次double去畸变。恢复使用邻域预测决定周期号，深度仍来自目标像素的实测相位，没有新增纯插值平滑。

局部相机坐标单位mm，X右、Y下、Z前。继续使用既有ICP的行向量约定`Pglobal=Plocal*Rrow+trow`，累积`Rg=Rrel*Rref`、`tg=trel*Rref+tref`，首组固定；每个绝对位姿仅应用一次。没有更改ICP候选求解、变换累积或全局优化算法。首尾检查只验收几何一致性，不改变位姿；本批9/9通过。

新增visibility沿用其他视角直接测量深度、四像素稳定插值、1mm容差和至少2个不同PAN方位的支持/冲突规则；三个俯仰不重复算成独立方位。遮挡归为未知。关闭深度图导出时只使用任务内部缓存，任务结束清理缓存。

## 已执行验证

验证根目录：`applications/reconstruction_gui/build/t16_integration_20261105/`。以下使用现有MSVC/VS2022 x64 Release、Qt6.5.3、PCL/OpenCV/HDF5/SDK配置，没有更换依赖。

- Windows GUI、ICP、capture_once、rotary_scan与online_scan均编译成功。
- GUI CTest 10/10，重建/配准/队列CTest 3/3，采集CLI CTest 1/1通过。GUI回归拦截实际任务子进程，验证16帧采集、单组重建、旋转采集/演示、离线多视角、在线任务、可选fusion开关、原图留存/失败清理及旧设置迁移。
- `native_pipeline24/matlab_equivalence.json`：同一384张David照片的全部24组，所有有效像素、float32深度值、XYZ值、点序及直接测量证据与已验证MATLAB结果完全一致。438份原照片/元数据/标定/模型输入SHA256不变；有意重建的ICP EXE不计为不变输入。
- `native_pipeline24/fusion_equivalence.json`：24组全局位姿与参考完全一致，merged文件逐字节一致（469560点）；全部24组visibility分类一致，支持420314、未知58793、冲突8002点的全部XYZ一致。
- `replay4_output/`：真实Windows在线启动器回放4组，逐组发布16帧完成标记，4/4重建和配准成功，首尾3/3检查通过。关闭各导出时没有原图副本、maps、逐组点云或候选诊断，内部缓存已移除；增量ICP实际执行。
- `replay_failure_output/`：生产者发布首组后以23退出，已完成组保留，任务报告不完整，不生成最终merged。
- `negative_cases.json`：错误运行参数YAML、相移命名错位、旧T40目录及重建中取消均拒绝，未生成点云。
- 最终Release EXE补充2组原图回放成功，`release_smoke2/pipeline_run.json`确认16帧、光学门限启用、旧深度后处理关闭；未显式传`--no-multiview-filter`时新T16也默认普通合并。旧T40投票/质量开关混用会被拒绝。
- GUI使用正常Windows平台插件启动/自动退出成功；新标定页面截图已检查。此前一次检查误指定offscreen，但部署目录只有windows插件，触发用户看到的Qt弹窗；改用正确平台后正常。Qt核心DLL与qwindows.dll均与配置的Qt6.5.3逐字节一致，无需重新安装Qt。

测试中的Qt临时文件写入在sandbox默认TEMP下被拒绝，已将**测试子进程**TEMP/TMP指向工作区测试目录后通过，没有修改系统权限或全局环境。Qt离屏控件测试使用配置的Qt安装目录中的offscreen插件，正式GUI使用随程序部署的windows插件。

没有实际连接相机/投影仪、启动投影或运动。本轮验证了离线算法与GUI任务接线；新16帧GUI实机采集仍需实验室验证。没有重新宣称绝对精度达到某指标。

## 文件范围与Git

主要新增：`t16_reconstruction.cpp/.h`、`verify_t16_reconstruction.py`、`export_t16_runtime.m`及本报告。修改GUI主窗口/路径校验及相关回归、Windows在线扫描启动器、单组采集命名选项、完成标记辅助函数、ICP接入点与Windows构建入口。有效标定、模型、照片和旧结果不改写；测试生成的大数组和回放副本在核验后清理，清单位于验证根目录。

已清理6533853160字节（约6.085GiB）可再生测试数组及80张哈希一致的回放照片副本，清单`cleanup_completed.json`。保留`native_pipeline24/group_maps/`全部24组浮点深度/证据、最终结果PLY、报告/日志和任务前备份；运行回归脚本需重新使用`--save-validation-data`生成已清理的验证数组。首次自动审批拒绝时没有执行删除；核对保留目录不在清单及其父路径后，限定范围清理通过。用户数据未删除。

遵守用户既有Git禁令，本轮未执行Git命令、暂存、提交或推送，无新commit。Jetson与旧T40发布包未部署、未覆盖。

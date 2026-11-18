# C++ reconstruction and rotary scan fusion

## Jetson T16 CUDA（2026-11-12）

Jetson 已部署 T16 相移/Gray 解码与连续深度映射的 CUDA 路径，GUI 默认 `auto` 有设备时使用 GPU；可用 `--reconstruction-backend cpu` 对照，无设备时 `auto` 回 CPU，显式 `cuda` 则报错。CPU 继续执行恢复、点序、滤波和 ICP，Windows 默认 CPU 构建保持可用。五组旧图 2,861,735 个原始点的相位/深度/证据/点云及位姿与 CPU 一致；GUI 参数三组完整回放中位 16.27734→12.91176 秒（各三次，缩短20.67651%）。详见 [T16 CUDA 验收](reports/T16_CUDA_20261112.md)。下方11月6日集成和CPU并行计时保留为历史基线。

## 在线任务协作停止（2026-11-12）

`--cancel-file` 与在线任务的 `pipeline.cancel` 会取消排队任务，并由正在运行的增量 ICP 轮询：覆盖候选线程、迭代、分块近邻查询、法线和参考组重试。取消使用独立异常向上传递，不作为普通候选失败继续重试；候选线程全部退出后才结束配准。重建队列已结束而 ICP 尚未结束时仍响应停止，取消后不启动后续组配准或最终融合，报告 `complete=false`。采集超时仍保留原有完整任务排空行为；显式停止才丢弃排队任务。

旧 David16 图像离线验证：活动 ICP 停止到退出 0.765 秒，重建队列已结束时停止 0.031 秒，等待新组时停止 0.173 秒；Windows `online_scan` 父子进程链停止 0.078 秒。以上为本机观测，不代表硬件释放或所有数据规模的延迟保证。正常三组回放修改前后 5 份 PLY 的 SHA256、全局/相对位姿、参考组、点数和边界一致，最终 95,984 点。后端 CTest 3/3、GUI CTest 11/11、Windows Release 和本地 ARM64 交叉编译通过；证据留在本地 `build/stop_checks_20261112/`，没有恢复用户已删除的运行结果、硬件采集或 Jetson 部署。

## Windows/Jetson GUI默认T16（2026-11-06）

Windows与Jetson GUI均已接入16像素周期、16帧版本，使用新实测棋盘标定及配套`native_runtime.yml`，重建运行时不调用MATLAB。新模式显式使用`--pattern-set t16-gc5`，不能与旧T40图像、标定或质量筛选开关混用。默认普通merged，`--t16-visibility`可额外导出无颜色三类融合结果。新模块共享Windows/Linux实现；T16当前使用CPU，Jetson原T40 CUDA实现仍保留。

GUI已为单组、离线多组和Windows在线任务传递完整配置；继续使用GUI即可。下面未指定`--pattern-set`的命令行示例仍属于保留的旧T40独立CLI，不能拿它代替新版GUI默认流程。具体参数、一次性运行配置导出和全部验证见[Windows T16集成报告](reports/WINDOWS_T16_GUI_INTEGRATION_20261106.md)。

## T16 CPU 重建耗时优化（2026-11-12）

连续映射按独立图像行、曲面恢复按同一半径内的独立候选使用 OpenCV 现有并行调度，最多 8 个分片。半径之间保持先后关系，原锚点、数值公式、阈值和点序保持；恢复状态使用字节存储，避免并行写位压缩标记。无需新增 GUI 选项，默认项目后端即使用该路径。日志新增 `[T16 timing]`，分别记录解码、逐像素深度、连续映射、短缝恢复、曲面恢复和点输出，便于区分等待阶段。

本机旧大卫三视角的串行/并行验证覆盖 2,038,167 个原始点、11 次运行；相位/深度/测量标记/原始点云/最终滤波点云在对应组文件哈希一致，并逐值匹配保存的 MATLAB 深度、XYZ 和标记。第 5 组各三次的整次耗时中位 14.85389→9.75863 秒，缩短 34.30254%；最后相邻一对为 8.78278→6.33093 秒。计时含启动、标定加载、验证导出和滤波，受本机负载影响，不能直接外推为整圈或 Jetson 的提速。

Windows Release、后端 CTest 3/3、中途取消及本机 ARM64 交叉编译通过。未进行 Jetson 部署或硬件采集。完整报告/计时在本地 `build/speed_20261112/`，构建及逐值回归证据在 `build/speed_checks_20261112/`。

## 已有点云的离线拼接质量报告

`analyze_registration_quality.py` 读取已完成运行的 `scan_run.json`、局部二进制 PLY、可用的 `registration_summary.csv` 和 `loop_quality.csv`，按保存的行向量全局位姿将每组点云变换一次，计算最终位姿下的精确双向最近邻距离。依赖 Python 3、NumPy、SciPy、Matplotlib；只读分析，不调用 ICP、重建、融合或硬件。

在项目根目录，使用已具备上述库的 Python 环境运行：

```powershell
python applications/reconstruction_cpp/analyze_registration_quality.py `
  --report applications/PST16_CyclicGC/matlab/results/multiview16_measured_20261105/registration/scan_run.json `
  --cloud-dir applications/PST16_CyclicGC/matlab/results/multiview16_measured_20261105/local_clouds `
  --output applications/reconstruction_cpp/build/registration_quality_run `
  --heatmaps 8
```

打开新输出目录中的 `index.html` 查看逐组状态、选中配对和已保存首尾配对的距离排名、统计总览及较大差异配对的双向三视图。`pairs.csv`、`groups.csv` 和 `summary.json` 保留完整数值精度；HTML 测量值显示 5 位小数。保存输入 SHA256，并在分析结束时再次核对。

默认对应距离范围为 5 mm，同时统计 ≤ 1 mm 的点占比。范围内 RMSE/P95 使用全部点且不裁剪，两个方向的均方误差等权汇总为对称 RMSE，排名按较差方向 P95 降序。原报告指标使用原 ICP 抽样和裁剪规则，两者不能直接当作算法前后对照。近邻范围内比例也不等于相机可见性重叠；灰色为超过对应距离范围，可能来自遮挡、视野差异或错位。热图是无符号欧氏距离，统一色标默认 0～1 mm，1～5 mm 内饱和红色，超过 5 mm 单独标灰。距离排名用于定位复核，不能单凭排名判为配准失败或尺寸误差。

统计覆盖完整点云，`--display-points` 仅限制画图点数，默认每方向 30,000 点。`--distance-mm`、`--tight-mm`、`--color-mm` 可调整统计范围与色标；`--workers` 默认 2，`--heatmaps` 指定绘制前多少对。未保存候选日志时只注明缺失；不会推测候选拒绝原因或新增首尾配对。没有逐组局部 PLY 的运行不能进行这项诊断。`--cloud-dir` 覆盖原记录的局部路径，文件名为 `<组名>_postprocessed_local.ply`，适用于已迁移结果或未保存 `localFile` 的报告。输出必须使用新的目录，且不能放入局部点云目录内部。

回归测试：`python -m unittest discover -s applications/reconstruction_cpp -p test_registration_quality.py -v`。本工具是独立 Python 诊断，不改变 C++ 引擎或其构建依赖。

### 共同可见候选验证

对全点热图中的可疑配对，可用 `validate_common_visibility.py` 结合已保存的 MATLAB v7.3 `continuous_mapping.mat`、直接测量标记及相机 YAML 进一步检查。额外依赖 h5py。源 PLY 与有限深度按 MATLAB 列优先顺序对应，工具会核对点数、深度和含畸变的像素回投，拒绝相机或数据顺序不匹配。

```powershell
python applications/reconstruction_cpp/validate_common_visibility.py `
  --report applications/PST16_CyclicGC/matlab/results/multiview16_measured_20261105/registration/scan_run.json `
  --cloud-dir applications/PST16_CyclicGC/matlab/results/multiview16_measured_20261105/local_clouds `
  --maps-dir applications/PST16_CyclicGC/matlab/results/multiview16_measured_20261105/groups `
  --camera applications/reconstruction_cpp/camera_calibration.yml `
  --baseline applications/reconstruction_cpp/build/registration_quality_run/summary.json `
  --output applications/reconstruction_cpp/build/common_visibility_run `
  --pairs 7:6 24:3 20:19
```

候选范围只按视野、两边局部深度连续性、表面朝向和源点云自身遮挡筛选；不按两组残差是否足够小筛点。默认法向半径 4 像素、局部深度跨度上限 3 mm、最小视向余弦 0.2、自遮挡缓冲 4 像素及容差 1 mm，使用本项目 MATLAB 相机模型的 1 基畸变像素。`--minimum-cosine` 和 `--self-margin-mm` 可用于参数敏感性对照。仅凭两份有误差的深度无法保证得到真实共同可见区，因此保守地称为“候选”。投影点落在目标表面后方可能是遮挡，也可能是配准偏差，只标注不剔除，仍计入关键指标。

输出 HTML、方向 CSV、完整 JSON 和逐点 NPZ（分类、近邻距离、投影深度差、目标法向残差、直接测量标记）。关键 RMSE/P95 不裁剪近邻距离；超过 5 mm 的候选也保留。近邻热图固定 0～1 mm，投影深度热图为 ±1 mm，直方图只显示 0～5 mm，饱和显示不改变统计。投影深度正值表示源点位于目标观测之后；法向残差沿朝向目标相机的局部法向。所有输入分析前后核对 SHA256，不改变点云或位姿，输出使用新目录。

运行相关回归：`python -m unittest discover -s applications/reconstruction_cpp -p "test_*.py" -v`。合成验证包含故意的 2 mm、10 mm 错位，检查大残差和“遮挡疑似”确实保留。

### 普通合并与支持融合对比

`compare_fusion_outputs.py` 只读比较已有普通合并和可见性支持融合。依赖与上面诊断相同（NumPy、SciPy、h5py、Matplotlib）。使用相同正交相机、物理比例、光照及点半径生成全场、主体和各人工区域的对比图；估计法向仅用于光照，不平滑 XYZ。对各来源组应用一次保存位姿，读取 `<组名>_visibility.mat` 的 `good/bad/unknown` 分类并追踪未覆盖观测。

先保存区域 JSON；`bounds` 为首组相机锚帧毫米坐标的 `[最小XYZ, 最大XYZ]`，含下界、不含上界。区域 `name` 使用不重复的英文字母、数字、下划线或短横线，保留名 `scene` 和 `object` 不可用。范围由用户显式指定，不是自动解剖分割。例如旧大卫的主体和眼部范围：

```json
{
  "object": {"bounds": [[-30, -34, 350], [20, 44, 415]]},
  "regions": [
    {"name": "eyes", "label": "眼部附近（人工范围）", "bounds": [[-20, -17, 354], [7, -6, 383]]}
  ]
}
```

```powershell
python applications/reconstruction_cpp/compare_fusion_outputs.py `
  --report applications/PST16_CyclicGC/matlab/results/multiview16_measured_20261105/registration/scan_run.json `
  --cloud-dir applications/PST16_CyclicGC/matlab/results/multiview16_measured_20261105/local_clouds `
  --fusion-dir applications/PST16_CyclicGC/matlab/results/multiview16_measured_20261105/fusion `
  --merged applications/PST16_CyclicGC/matlab/results/multiview16_measured_20261105/registration/rotary_icp_merged.ply `
  --supported applications/PST16_CyclicGC/matlab/results/multiview16_measured_20261105/fusion/fusion_supported.ply `
  --regions regions.json `
  --output applications/reconstruction_cpp/build/fusion_comparison_run
```

打开 `index.html`；完整参数和双向覆盖在 `summary.json`，全部来源组计数在 `source_contributions.csv`，输入哈希在 `input_manifest.json`。`--coverage-mm` 默认 0.5；近邻查询对照完整输出，不限制在裁剪区域内。空间覆盖采用固定零原点 0.2 mm 体素。输出需使用新目录且在源点云目录之外。分析结束时再次核对所有输入哈希。

可选 `--diagnostic-dir applications/reconstruction_cpp/build/common_visibility_run`，追踪前述候选距离 >1 mm 的逐点诊断，输出 `flagged_traces.csv`。会检查诊断所用报告及全部局部点云哈希；不能混用不同扫描或修改后的源数据。

近邻覆盖不是尺寸准确率，也不表示某条原始观测参与了输出；参与情况以保存分类为准。普通/支持输出分别体素平均，不是严格子集，输出点数相减不是被删的原始观测数。来源计数包含跨组重复观测，人工框中可能包含背景。旧大卫对比显示支持输出减少散点，同时眼部存在支持不足造成的覆盖损失；本工具不更改默认融合、阈值、位姿或 GUI。回归命令沿用上面的 `test_*.py`。

### 单方位细节保留的独立离线试验

`trial_detail_retention.py` 在已有支持输出上添加独立候选层，不改变引擎或默认融合。依赖 Python、NumPy、SciPy、h5py、Pillow、Matplotlib。需要上述点云/深度/相机/区域 JSON、保存融合分类，以及与每组 `reconstruction_stats.mat` 中 `inputDir` 一致的 16 帧原始采集目录。会拒绝来源不符、点序或回投不符、原图尺寸不符的数据；该试验要求原采集目录可用。

```powershell
python applications/reconstruction_cpp/trial_detail_retention.py `
  --report applications/PST16_CyclicGC/matlab/results/multiview16_measured_20261105/registration/scan_run.json `
  --cloud-dir applications/PST16_CyclicGC/matlab/results/multiview16_measured_20261105/local_clouds `
  --maps-dir applications/PST16_CyclicGC/matlab/results/multiview16_measured_20261105/groups `
  --capture-dir applications/PST16_CyclicGC/image_saved/rotary_objects/david16_trial_order_fixed `
  --fusion-dir applications/PST16_CyclicGC/matlab/results/multiview16_measured_20261105/fusion `
  --merged applications/PST16_CyclicGC/matlab/results/multiview16_measured_20261105/registration/rotary_icp_merged.ply `
  --supported applications/PST16_CyclicGC/matlab/results/multiview16_measured_20261105/fusion/fusion_supported.ply `
  --camera applications/reconstruction_cpp/camera_calibration.yml `
  --regions regions.json `
  --output applications/reconstruction_cpp/build/detail_retention_run
```

规则依次为：已有 `unknown`、一个 PAN 方位支持、没有任何保存的冲突、直接测量标记；PS1～4/White/Black 中幅值 ≥8、对比度 ≥20、调制度 ≥0.6、闭合误差 ≤0.1、最大强度 <245；源视角直接测量点的 8 近邻（含查询点）最远 ≤0.5 mm、PCA RMS ≤0.06 mm、最小/次小特征值比 ≤0.05、视向余弦 ≥0.3。支持点占据的固定零原点 0.5 mm 格按 26 邻接连通，以包含原支持点最多的分量作附着参考，候选到该部分 ≤1.5 mm。该规则假设主要对象连通，多物体或断裂模型需另行验证。`--all-support-anchors` 可关闭连通约束，作为散点回流消融；`--no-render` 只输出点云和统计。

全部原支持点及顺序保持，候选按固定零原点 0.2 mm 格平均，排除已有支持占据格。输出无颜色 double XYZ PLY，支持输入为 float 时其数值也逐值保持。`trial_supported_plus_details.ply` 为完整试验模型，`candidate_details.ply` 为新增层，`strict_supported_plus_details.ply` 为调制度 ≥0.8、附着距离 ≤0.75 mm 的严格对照。HTML 提供普通/支持/试验同相机、比例、点半径、光照三列图；`coverage.csv`、`strict_coverage.csv`、`source_counts.csv`、完整 JSON、输入 SHA256、逐组候选索引/质量 NPZ 和新增体素计数可供复核。输出必须使用源目录外的新目录。

人工区域只用于展示和评价，不筛候选。覆盖采用普通输出到完整支持/试验模型 ≤0.5 mm 精确近邻；它不表示准确率，新增单方位候选也没有获得新的跨方位验证。框外计数只作为背景风险代理，不能证明框内没有散点或模型没有重影。旧大卫主连通试验新增 454 点，眼部覆盖 96.66789%→97.33333%，框外没有新增；无连通约束则新增 965 点、框外新增 472 点。默认生产流程保持不变。

相关回归：`python -m unittest discover -s applications/reconstruction_cpp -p "test_*.py" -v`。包含光学异常、单方位/冲突约束、几何异常、负坐标体素、连通点数权重、三列渲染、输入来源和输出保护及支持点逐值保持。

### 单视角相位降噪对照已收束

独立 MATLAB 函数 `applications/PST16_CyclicGC/matlab/trial_phase_filter.m` 仅用于固定旧数据试验，没有接入 C++ 或默认重建。无参数调用可运行 7 组合成检查；正式调用 `[phase,changed] = trial_phase_filter(originalPhase,depth,directEvidence)`，只调整已有直接测量像素，完整邻域及相位/深度边缘条件不满足时保持原相位。相位变动后仍须通过原标定模型求深度，并检查有限掩膜不变及位移限额，不能直接当作新深度使用。

旧大卫三视角、ball6 和 board1 的同点对照未见实质改善：球面 RMSE 0.04017→0.03818 mm，平板 0.26248→0.26221 mm，眼部缺口保持。同视角外观和几何收益未达到预设门槛，故停止这条微调路线，默认流程原样保留。完整报告和独立脚本留本地 `build/single_view_phase_20261112/`、`build/single_view_checks_20261112/`。后续方向按用户选择转为重建/拼接速度与等待时间。

## 一次启动采集、重建与拼接（Windows）

在项目根目录运行：

```powershell
& .\applications\rotary_scan\build\Release\online_scan.exe
```

程序自动生成本次运行独立的图像目录
`applications/image_saved/rotary_objects/online_<时间编号>/` 和结果目录
`applications/reconstruction_cpp/results/current/online_<时间编号>/`，并打印绝对路径。
一次启动即可完成标定加载确认、24 组蛇形俯仰采集与后台重建、ICP 配准和融合。
拍摄与逐组重建并行；第三组重建完成后即启动增量 ICP，与后续采集和重建并行。
待配准组由后续视角回溯；最终融合复用已验收位姿。缺少完整姿态表时记录原因，退回队列结束后的常规配准。
入口内部管理两个子进程，均在同一控制台输出，不需手动启动两个窗口。
在线入口会对每组尝试所有已注册参考候选，再按验证 RMSE 选择变换；这比找到第一个通过的候选更慢，
但适合当前交错的 65°/90°/115° 俯仰布局，可减少错误参考导致的累计拼接偏差。

需要指定目录时，两者必须为新目录或空目录：

```powershell
& .\applications\rotary_scan\build\Release\online_scan.exe `
  --input 'applications/image_saved/rotary_objects/online_david_01' `
  --output 'applications/reconstruction_cpp/results/current/online_david_01'
```

`--dry-run` 只检查路径、打印流程，不连接硬件、不创建目录。
真实扫描为 8 方位 × 3 俯仰共 24 组，运动参数沿用 rotary_scan。
先确认相机、投影仪和串口可用；正常启动入口就会实际采集并运动平台。
采集失败会通知重建端排空已收到的组、记录失败并退出，不生成成功融合结果。
最终 PLY 为结果目录中的 `rotary_icp_merged.ply`；配准失败时遵循现有不完整结果规则。
诊断包括图像目录的 `online_session.txt`、`capture_process.status`，结果目录的
`pipeline_events.csv`、`pipeline_status.csv`、`pipeline_run.json` 和 `scan_run.json`。
逐组文件是否保存由 [ICP_reconstruction.cpp](ICP_reconstruction.cpp) 顶部的三个独立开关控制：
`kSaveOriginalImages`、`kSaveDepthMaps`、`kSavePostprocessedPointClouds`。修改为 `true` 或 `false`
后重新编译即可；在线采集和离线重建都会使用同一组开关，不需要添加保存相关的命令行参数。
深度图开关还会保存绝对相位、有效掩膜和光学质量图，便于检查解码质量。

入口是 Windows 进程管理适配层，未修改解码、滤波、ICP 数学流程。
本机 MSVC x64 Release 构建命令（复用两个工程各自的现有 build）：

```powershell
cmake --build applications/rotary_scan/build --config Release --parallel 2
cmake --build applications/reconstruction_cpp/build --parallel 2
```

无需重新安装或编译 PCL/OpenCV/HDF5。入口读取现有
`reconstruction_cpp/build/runtime_directories.txt` 为重建子进程设置 DLL 路径。
无需启动 PowerShell 子进程或依赖 shell 参数转义。

离线连续到达验证使用 `--replay-input`，不会打开硬件；验证命令、结果和限制见
[单入口验证报告](reports/ONLINE_SCAN_VALIDATION.md)。真实硬件边拍边重建仍需现场验证。

## 目录导航（2026-10-16 整理后）

根目录保留 4 个 C++ 源文件、3 个头文件、CMake、相机 YAML、启动脚本和验证工具。

最新改进：默认最近通过参考组、双线程候选、光学质量门控及遮挡感知融合筛选。
参数、实测速度、对照开关和限制见 [提速与质量验证](reports/SPEED_QUALITY_VALIDATION.md)。
最新 18 组俯仰 David / 牙齿结果分别在 `results/current/david_18views/` 和
`results/current/teeth_20views/`；`results/current/cube/` 为本次用户局部点云复用测试。
原始局部点云保留，跨视角保留/排除点分别在 `fusion_pointclouds/` / `rejected_pointclouds/`。
`build/` 是唯一的 MSVC x64 Release 编译目录，不要移动它或删除运行所需 DLL。

| 目录 | 内容 |
|---|---|
| `results/current/david_18views/` | 当前大卫 18 组俯仰扫描结果，18/18 组成功，534,936 点 |
| `results/current/teeth_20views/` | 保留的牙齿质量流程结果，20/20 组成功 |
| `results/current/cube/` | 保留的立方体拼接结果 |
| `results/validation/david_18views_without_visibility/` | 18 组俯仰扫描、关闭跨视角过滤的对照 |
| `results/archive/` | 早期版本、阴影试验、重复和中断运行；原数据全部保留 |
| `results/archive/01_full_scan_images/` | 历史固定 Y 轴牙齿结果；保留原始图像重建的相位和深度图 |
| `results/validation/04_full_scan_matlab_reference/` | 使用 MATLAB 单组点云的 C++ 拼接对照结果 |
| `results/validation/05_pair_registration_matlab_compare/` | group_002 → group_001 配准点云、候选评分和 MATLAB 对照 |
| `results/validation/05_pair_registration_matlab_compare/cpp_regression/` | 最新 C++ 回归报告；重复 PLY 已去重，使用父目录 PLY |
| `results/validation/08_single_view_group001/` | 第 1 组相位/深度图、局部/原始/体素点云和验证报告 |
| `results/validation/09_single_view_group018/` | 第 18 组数值差异调查的图、点云和验证报告 |
| `results/archive/10_legacy_initial_reconstruction/` | 早期构建结果，与正式版本不同，仅保留用于追溯 |
| `results/validation/06_pair_registration_legacy_regression/` | 新版保留旧固定轴配准的回归验证 |
| `results/validation/07_recovery_self_test/` | 人工构造的跳组回溯测试，不是实际扫描 |

| `reports/` | 总验证报告、回溯/失败测试、运行日志和整理清单 |

完整中文导航见 results/README.md 是本机结果目录导航；生成的结果文件不随源码分发。。目录仅移动，点云内容未改变。

完整结果目录内，`rotary_icp_merged.ply` 为最终点云，`group_pointclouds/`
为逐组后处理局部点云，`group_maps/` 为相位/深度/掩膜图，`attempts/`
为逐次配准候选诊断。`registration_summary.csv` 和 `scan_run.json` 提供索引。
整理仅改变保存目录和验证工具路径，重建算法、ICP 阈值和相机标定未改变。

三个开关设为 `true` 时，每组输出如下：

- `group_images/group_NNN/`：该组原始 BMP 图像。
- `group_maps/group_NNN/`：绝对相位、深度、有效掩膜和光学质量图。
- `group_pointclouds/group_NNN_postprocessed_local.ply`：后处理后的局部点云。

只修改这些保存开关时，重新编译重建工程即可：

```powershell
cmake --build applications/reconstruction_cpp/build --config Release --parallel 2
```

例如处理 24 组数据：

```powershell
& .\run_reconstruction.ps1 -ProgramArguments @(
  '--full-scan', '--expected-groups', '24',
  '--input', 'applications\image_saved\rotary_objects\YOUR_SCAN',
  '--output', 'results\archive\my_24_group_scan'
)
```

原图会占用较多空间；当前 T16 方案 16 张 4096×3000 BMP 每组约 188 MB，24 组约 4.5 GB。旧 T40 方案为 18 张，每组约 211 MB。具体占用随实际位深与文件头略有差异，可先跑一组核对。
每组会复制输入目录中的 BMP 文件，原始采集目录不会被移动或修改。
任一输出类别都可以单独关闭，不影响另外两类，也不改变解码、深度计算、点云滤波或 ICP 结果。

阶段 A 的大型原始 `.bin` 验证数组已清理；现有报告、原始/体素 PLY 均保留。
若要重新执行 `validate_stage_a`，先对相同输出目录运行
`--phase-a-only --group group_001 --save-validation-data`，第 18 组同理。
Windows 启动请使用 `run_reconstruction.ps1`，避免缺少 `hdf5.dll` 的搜索路径。

`ICP_reconstruction.cpp` currently implements per-group phase decoding, HDF5
depth calibration streaming, depth filtering, camera rays, point generation,
and point-cloud filtering. Axis-constrained registration is now implemented
and validated on a real pair against the original MATLAB local functions.
The full-scan driver manages Registered/Pending/Failed groups, skips rejected
groups, retries them against newly registered references, and fuses each
registered local cloud exactly once. Reusing saved postprocessed PLYs is an
explicit input mode; MATLAB cache MAT files are not imported.
The original MATLAB reconstruction files are not modified by this project.

## Windows build

Local verified compiler: Visual Studio 2022 Community, MSVC 14.44.35207,
x64. The successful configuration uses Ninja and Release, C++17, OpenCV
4.5.5, Eigen, PCL 1.15.0 and the existing Anaconda HDF5 C library.

Run from the repository root in **Developer PowerShell for VS 2022**, targeting
x64. These dependency paths describe the current machine; pass other paths
on another machine. Reuse the single `applications/reconstruction_cpp/build`
directory. Keep the existing generator and dependency configuration.
Before configuring, set VCPKG_ROOT, OpenCV_DIR, OPENCV_BIN, HDF5_ROOT, and HDF5_BIN to paths on this machine.

```powershell
cmake -S applications/reconstruction_cpp -B applications/reconstruction_cpp/build -G Ninja `
  -DCMAKE_BUILD_TYPE=Release `
  -DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake `
  -DVCPKG_TARGET_TRIPLET=x64-windows `
  -DEigen3_DIR=$env:VCPKG_ROOT/installed/x64-windows/share/eigen3 `
  -DPCL_DIR=$env:VCPKG_ROOT/installed/x64-windows/share/pcl `
  -DOpenCV_DIR=$env:OpenCV_DIR `
  -DHDF5_ROOT=$env:HDF5_ROOT `
  -DRECONSTRUCTION_REQUIRE_PCL=ON `
  "-DRECONSTRUCTION_RUNTIME_DIRS=$env:VCPKG_ROOT/installed/x64-windows/bin;$env:OPENCV_BIN;$env:HDF5_BIN"
if ($LASTEXITCODE -ne 0) { throw 'CMake configuration failed' }

cmake --build applications/reconstruction_cpp/build --parallel 2
if ($LASTEXITCODE -ne 0) { throw 'Compilation failed' }
```

## Run a single group

```powershell
$env:PATH = "$env:VCPKG_ROOT/installed/x64-windows/bin;$env:OPENCV_BIN;$env:HDF5_BIN;" + $env:PATH

& applications/reconstruction_cpp/build/ICP_reconstruction.exe --inspect-calibration

& applications/reconstruction_cpp/build/ICP_reconstruction.exe `
  --phase-a-only --group group_001 --save-validation-data `
  --output applications/reconstruction_cpp/results/validation/08_single_view_group001
```

### MATLAB-style single-frame validation

For the next-stage single-view migration, use `--single-frame`. This mode
keeps the standalone MATLAB settings: camera-Z depth 200--500 mm, the
validated Gray-boundary recovery and saturation masks, no extra C++ optical
quality gate, no depth-map smoothing/outlier pass, then the same 0.2 mm grid
average and 24-neighbor/1.5 statistical point-cloud filter.

```powershell
& applications/reconstruction_cpp/run_reconstruction.ps1 -ProgramArguments @(
  '--single-frame', '--group', 'group_001',
  '--input', 'applications/image_saved/rotary_objects/david',
  '--save-validation-data',
  '--output', 'applications/reconstruction_cpp/results/validation/22_single_frame_david_group001'
)
```

The output contains `single_frame_summary.json`, the local PLY under
`group_pointclouds/`, and optional float32 validation arrays. Compare with the
unchanged MATLAB scripts by running MATLAB from the repository root:

```matlab
addpath('applications/reconstruction_cpp');
cppOutput = fullfile('applications', 'reconstruction_cpp', 'results', ...
  'validation', '22_single_frame_david_group001');
inputRoot = fullfile('applications', 'image_saved', 'rotary_objects', 'david');
validate_single_frame(cppOutput, inputRoot, 'group_001');
```

The verified David group 001 comparison has identical phase/depth masks,
phase error below 1.6e-5 rad, depth error below 6.2e-5 mm, identical raw and
final point counts, and identical postprocessing when both implementations
consume the same C++ raw points. Strict final-cloud nearest-neighbor differences
up to 0.092 mm are retained in the report as float32 voxel-boundary effects;
they do not indicate a filtering-algorithm mismatch.

Default input is `applications/image_saved/rotary_scan`. Default calibration is
`applications/reconstruction_matlab/depth_results/depth_calibration.mat`,
read by column hyperslabs in its verified `[W,H]` and `[3,W,H]` HDF5 layout.
The camera YAML is `camera_calibration.yml` beside the source. Default output
is `applications/reconstruction_cpp/results/latest_scan`; use `--output` to keep
separate runs and to preserve earlier MATLAB results during comparisons.

## Hybrid rotary registration

The default full scan mode is `hybrid`. It first runs free point-to-plane ICP
on up to six adjacent pairs, estimates the physical rotation axis by robust
majority consensus, then runs axis-constrained point-to-plane ICP using that
axis. A free result is accepted only when its axis remains within the configured
consistency limit. If the probes do not agree, the run stops with diagnostics
instead of silently trusting the nominal Y axis. `legacy-axis` remains available
for the MATLAB point-to-point regression path.

```powershell
# Reuse already postprocessed local clouds without repeating stage A.
& applications/reconstruction_cpp/run_reconstruction.ps1 -ProgramArguments @(
  '--full-scan',
  '--local-cloud-dir', 'applications/reconstruction_matlab/reconstruction_results/rotary_results/david/group_pointclouds',
  '--registration-mode', 'hybrid',
  '--output', 'applications/reconstruction_cpp/results/archive/03_full_scan_david_hybrid'
)

# Explicitly use a measured axis, disabling automatic axis estimation.
& applications/reconstruction_cpp/run_reconstruction.ps1 -ProgramArguments @(
  '--full-scan', '--rotation-axis', '0.08644,0.97474,0.20588',
  '--output', 'applications/reconstruction_cpp/results/manual_axis_run'
)
```

To change the reconstruction input folder, prefer the runtime argument
`--input DIR`; it requires no source edit or rebuild. The default is defined in
`defaultOptions()` in `ICP_reconstruction.cpp` if you want to change the
permanent default. For local-cloud mode, use `--local-cloud-dir DIR` instead.

After changing C++ parameters, rebuild the existing single directory from a
VS 2022 x64 Developer PowerShell (the project uses CMake/Ninja, MSVC 14.44.35207):

```powershell
cmake --build applications/reconstruction_cpp/build --parallel 2
```

If the shell is not a VS Developer shell, initialize it first:

```powershell
# Open an x64 Developer PowerShell for VS 2022, then run the build command above.
```

Run the built-in regression tests with:

```powershell
& applications/reconstruction_cpp/run_reconstruction.ps1 -RunTests
```

也可以在 `build` 目录直接运行（PowerShell）：

```powershell
Set-Location applications\reconstruction_cpp\build
$env:PATH = "$env:VCPKG_ROOT/installed/x64-windows/bin;$env:OPENCV_BIN;$env:HDF5_BIN;" + $env:PATH
.\ICP_reconstruction.exe --full-scan --input '.\path\to\scan' --output '..\results\my_new_scan'
```

`--input` 仅设置输入路径，必须另外指定 `--full-scan` 才会执行配准融合。
仅重建某一组时改用 `--phase-a-only --group group_001`。
输入目录下直接放 `group_001` 至 `group_020`；相对输入/输出路径按当前
工作目录解析。默认完整扫描模式为 hybrid。
配准验收还可以通过 `--min-overlap FRACTION` 设置双向重叠率下限；它同时约束
source→target 和 target→source 的重叠率，默认值为 `0.65`。独立双向 RMSE 上限
默认是 `0.50 mm`，可通过 `--max-rmse MM` 修改。低质量候选会被拒绝，扫描器会
继续尝试其他已注册参考组：

默认参考组策略为 `exhaustive`，与 Kuromi 验证运行一致；需要优先速度时可显式
使用 `--reference-policy nearest-accepted`。

```powershell
& .\run_reconstruction.ps1 -ProgramArguments @(
  '--full-scan', '--input', '.\path\to\scan',
  '--output', 'results\my_scan'
)
```

可通过 `--min-overlap 0.30 --max-rmse 5.0` 恢复早期宽松验收值。收紧门槛可能
留下未解决组；应结合
`registration_summary.csv` 检查回退参考组、RMSE 和最终点云，不应把它当作
单独的几何正确性证明。
详细数学和流程说明见 本机 reports/CPP_REGISTRATION_FLOW.md 记录配准数学和流程；该报告不随源码分发。。

Output contains scaled phase/depth PNGs and the depth mask under `group_maps`,
and local PLYs under `group_pointclouds`. Coordinates and depths are in mm,
in the local camera frame, with MATLAB's 1-based pixel coordinates preserved.
The validation switch additionally saves unquantized float32, row-major,
little-endian phase/depth arrays and PLYs before statistical filtering.
Validation data is optional and adds approximately 110 MB per group before
MATLAB reference dumps. Do not enable it for all groups merely to save PLYs.

## MATLAB comparison

In MATLAB, add this directory to the path and run:

```matlab
export_camera_calibration
report = validate_stage_a;
```

The camera exporter reads the actual `cameraParameters` object, transposes
`IntrinsicMatrix` into conventional K, and exports dimensions and distortion.
The comparison reads the current `reconstruction_ICP.m` local functions into
a temporary callable driver and removes that driver after execution. The C++
executable does not use MATLAB; this script is only a regression reference.

`results/validation/08_single_view_group001/matlab_comparison.json` records masks, counts, errors,
coordinate ranges, camera-export agreement, and two postprocessing comparisons:

- Strict end-to-end: independently reconstructed MATLAB and C++ points.
- Same input: MATLAB postprocessing applied to the identical C++ raw points,
  isolating filtering from upstream floating-point voxel-boundary changes.

The reference `gridAverage` anchors its grid at the minimum XYZ, unlike the
default PCL zero-origin grid. The installed MATLAB `pcdenoise` consumes squared
KNN distances; PCL's standard SOR consumes Euclidean distances. The port uses
MATLAB's grid definition and PCL exact KNN with the reference squared-distance
statistic, retaining 0.2 mm, 24 neighbors and the 1.5 standard-deviation multiplier.
No thresholds are adjusted to force agreement.

All phase/depth and raw-point checks retain their original tolerances. Strict
end-to-end postprocessing checks remain recorded even if same-input checks
pass. Float32 `atan2` implementations can differ by one ULP, moving an individual
point across a voxel boundary and changing the two voxel centroids. Inspect
`pixelsCrossingVoxelBoundary` and both comparisons before interpreting a pass.

## Axis-constrained pair registration

Reuse the same DLL PATH and build instructions above, then run from the root:

```powershell
ctest --test-dir applications/reconstruction_cpp/build --output-on-failure

& applications/reconstruction_cpp/build/ICP_reconstruction.exe `
  --register-pair `
  --source-cloud applications/reconstruction_cpp/results/validation/04_full_scan_matlab_reference/group_pointclouds/group_002_postprocessed_local.ply `
  --target-cloud applications/reconstruction_cpp/results/validation/04_full_scan_matlab_reference/group_pointclouds/group_001_postprocessed_local.ply `
  --nominal-step 18 `
  --output applications/reconstruction_cpp/results/validation/05_pair_registration_matlab_compare
```

The PLY input must contain only float XYZ vertices in binary little-endian
format, as written by the existing MATLAB/C++ programs. This mode reads
postprocessed clouds and does not decode images or filter the local clouds
again. The existing MATLAB-compatible grid average creates the 1.0 mm ICP
inputs. Units are mm. The target local camera frame is the pair's output frame.

`icp_registration.cpp` ports `marker_free_icp`, `axis_constrained_icp`,
`fit_axis_constrained_transform`, `axis_angle_matrix` and
`validate_icp_candidate`. Eigen performs the constrained fit; the FLANN
dependency supplied by PCL performs exact double-precision nearest-neighbor
search. No six-degree-of-freedom ICP solver is used. For nominal 18 degrees,
the Y-axis direction -1 searches seeds -8 through -28 degrees in steps of -2.
Each iteration fits the original source against the nearest matched target,
keeping the best 35% (at least six), for at most 40 iterations. Acceptance
retains rigid-transform, 2000 mm translation, 5 mm correspondence distance,
30% bidirectional overlap, 5 mm independent trimmed RMSE, angular bounds
and 5000 mm transformed-coordinate checks. Selection minimizes verified RMSE
plus 0.20 times angular error, not raw solver RMSE.

The MATLAB convention is `target = source * Rrow + trow`. Composition into
a reference pose uses `Rglobal = Rrelative * Rreference` and
`tglobal = trelative * Rreference + treference`. JSON also exports the
equivalent conventional column-vector homogeneous matrix with `Rrow'`.
Negative `--nominal-step` handles a later reference (e.g. 19 to 20: -18).
The pair mode keeps the search half-range at 10 degrees for 36-degree steps,
and applies MATLAB's 2.0 prior weight to steps larger than 18 degrees.

Outputs:

- `source_icp.ply`, `target_icp.ply`: identical inputs for MATLAB comparison.
- `candidates.csv`: all seeds, scores, solver/verified RMSE, bidirectional
  overlap, translations, rejection reasons, iterations and score ranks.
- `registration_result.json`: acceptance status and selected row/column pose.
- `source_registered.ply`, `pair_merged.ply`: accepted transformed source and
  pair fusion, using MATLAB's 0.2 mm output voxel size. Failed runs return
  exit code 2 and write diagnostics without a new merged cloud; any old PLY
  in a reused directory belongs to the earlier run. Inspect the current JSON.

MATLAB regression (verification only; the C++ runtime does not need MATLAB):

```matlab
addpath('applications/reconstruction_cpp');
report = validate_registration_pair;
```

The script reads the original functions into a temporary driver, checks
downsampling on the real input clouds, compares all candidate fields and
the selected transform, and saves `matlab_candidates.csv`,
`matlab_registration_reference.mat` and `matlab_comparison.json` in the pair
output directory. See `reports/REGISTRATION_VALIDATION.md` for the measured results.

## Runtime DLLs and launcher

Use `run_reconstruction.ps1` to start the executable or CTest. It reads
`build/runtime_directories.txt`, generated from `RECONSTRUCTION_RUNTIME_DIRS`,
and adds the installed library bin directories to PATH for this process only.
The current HDF5 DLL is in `$env:HDF5_BIN`; it is not copied
into the source/build directory. Launching the EXE directly without that PATH
can produce missing `hdf5.dll`, `pcl_kdtree.dll` or `lz4.dll` errors. CTest also
receives the configured runtime directories. No system PATH modification is
required. The script selects `build/Release/ICP_reconstruction.exe` for the
Visual Studio generator and checks the key runtime DLLs before starting.

```powershell
& applications/reconstruction_cpp/run_reconstruction.ps1 -RunTests
```

## Full 20-group scan

Commands below are the actual tested inputs, run from the repository root.
Explicit output directories preserve previous MATLAB results.

```powershell
& applications/reconstruction_cpp/run_reconstruction.ps1 -ProgramArguments @(
  '--full-scan', '--expected-groups', '20',
  '--input', 'applications/image_saved/rotary_scan',
  '--output', 'applications/reconstruction_cpp/results/archive/01_full_scan_images'
)

# Reuse existing postprocessed local PLYs without decoding/filtering again.
& applications/reconstruction_cpp/run_reconstruction.ps1 -ProgramArguments @(
  '--full-scan', '--expected-groups', '20',
  '--local-cloud-dir', 'applications/reconstruction_cpp/results/validation/04_full_scan_matlab_reference/group_pointclouds',
  '--output', 'applications/reconstruction_cpp/results/validation/04_full_scan_matlab_reference'
)
```

`group_001` fixes the global camera frame (mm). ICP maps the source group to
the reference group's **local** frame. For row vectors,
`Rglobal = Rrelative * Rreference` and
`tglobal = trelative * Rreference + treference`. The exported column matrices
satisfy `Tgroup_to_global = Treference_to_global * Tgroup_to_reference`.
The relative initializer is applied inside the unchanged solver, once.

Nominal angle is `18 * (sourceID-referenceID)`; direction -1 then sets the
signed search. Thus 20 to 18 searches around -36 degrees, and 19 to 20 around
+18 degrees. MATLAB's half-range is `max(10,5*abs(ID gap))`, search step 2
degrees, prior weight 0.20 for adjacent groups and 2.0 for larger gaps.

Only Registered groups are references. Try untried references within four
scan steps, nearest first, with preceding groups first for equal distance;
choose the accepted result with minimum verified RMSE, as MATLAB does.
If this window fails, extend to other Registered references nearest first
until one passes. A rejected group remains Pending with its cloud/diagnostics.
Every newly Registered group triggers backtracking through earlier Pending
groups. Each ordered pair is tried once. Final unresolved groups become Failed.

Registered poses are immutable. A Pending group cannot have registered
descendants, so recovering it creates a new reliable branch without changing
any existing poses. Dependency checks verify composition, acyclicity, rigid
matrices and full-resolution global coordinate bounds. Fusion is performed
once at the end from unique registered group IDs, followed by the existing
MATLAB-compatible 0.2 mm voxel averaging. Acceptance thresholds are unchanged.

Outputs:

- `group_maps/`: per-group phase/depth/mask PNGs in image mode; disable with
  `--no-save-maps`.
- `group_pointclouds/`: postprocessed local XYZ PLYs; disable with
  `--no-save-group-clouds`. These are retained even for rejected registration.
- `registration_summary.csv`: each group's state/reference/angles/translation,
  both overlaps, RMSE, counts, recovery flag and failure reason.
- `registration_attempts.csv` and `attempts/*/candidates.csv`: every attempted
  reference and all candidate diagnostics, including rejected attempts.
- `scan_run.json`: parameters, all local-to-global poses in both conventions,
  attempts, state events, registered/recovered/unresolved lists and final bounds.
- `rotary_icp_merged.ply`: binary XYZ float32 result, only for complete scans,
  exit code 0. Incomplete scans return 2 and write `rotary_icp_partial.ply` if
  any groups registered. With no reliable anchor, write diagnostics only.

## Trusted multiview shadow trial

For a previously finalized scan, the optional `--trusted-multiview` policy
filters only source points whose saved normalized modulation or phase-closure
quality is weak. A reference view may vote only when its signal is stronger,
its measured depth neighborhood is stable, and its local surface geometry is
usable. Two reliable foreground contradictions are required; a reliable
support vetoes deletion, while occlusion or missing evidence is retained.
This is a conservative diagnostic policy and does not change phase decoding,
ICP acceptance, or the default strict policy.

```powershell
& applications/reconstruction_cpp/run_reconstruction.ps1 -ProgramArguments @(
  '--multiview-only', '--trusted-multiview', '--multiview-group', '17',
  '--multiview-tolerance', '0.5',
  '--scan-report', 'applications/reconstruction_cpp/results/archive/15_david_quality_fusion/scan_run.json',
  '--maps-dir', 'applications/reconstruction_cpp/results/archive/15_david_quality_fusion/group_maps',
  '--input', 'applications/image_saved/rotary_objects/david',
  '--output', 'applications/reconstruction_cpp/results/archive/26_david_trusted_views_group017/trusted_05mm'
)
```

The trial writes kept/rejected PLYs, a per-point CSV containing source optical
metrics and skip counters, and a JSON summary. The independent verifier is:

```powershell
& python applications/reconstruction_cpp/reports/verify_trusted_multiview.py `
  applications/reconstruction_cpp/results/archive/26_david_trusted_views_group017/trusted_05mm
```

The saved comparison image is `results/archive/26_david_trusted_views_group017/group017_comparison.png`.
Retained points are not ground truth; visual and cross-view checks are still
required before applying the policy to a full scan.

Old PLY files in a reused output directory are preserved. The **latest**
`scan_run.json` is authoritative: `finalized`, `complete`, `outputWritten` and
`finalPly` determine whether this run produced a complete or partial result.
An interrupted/in-progress scan cannot be treated as a complete output.
Candidate CSVs and scan diagnostics are always written; there is no imported
MATLAB local-cache/checkpoint format. Extra raw validation arrays remain
optional (`--save-validation-data`).

## Full-scan verification

`verify_scan_output.py` requires Python 3 and NumPy only for verification.
It checks JSON/CSV/PLY structure, chronological reference reliability,
pose composition/row-column conversion, acyclicity, selected acceptance,
unique fusion, bounds and independent vectorized final voxel centroids.
Local PLYs must be saved for independent fusion checks. Synthetic tests use
the C++ test cloud/pose assertions instead of saved local PLYs.

```powershell
& python applications/reconstruction_cpp/verify_scan_output.py applications/reconstruction_cpp/results/archive/01_full_scan_images

& python applications/reconstruction_cpp/verify_scan_output.py applications/reconstruction_cpp/results/validation/04_full_scan_matlab_reference
```

Actual runs registered 20/20 groups in both modes; recovered 0, unresolved 0.
The deterministic recovery test separately demonstrates successful recovery
of group 19 through group 20, permanent failure without silent fusion, and
unavailable-anchor handling. The original-image run produced 1,059,783 final
points; MATLAB-cloud reuse produced 1,059,782, exactly matching MATLAB's final
PLY coordinates. See the validation report for numerical differences and
limitations. Hardware acquisition, loop closure and global pose optimization
are not part of this verification.

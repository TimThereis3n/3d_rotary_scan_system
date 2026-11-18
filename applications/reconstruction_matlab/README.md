# MATLAB 标定与重建（参考与对照，非主线）

> 当前主线采集与重建均由 C++ 实现，本目录是最初的算法验证与标定跳板，现仅作参考实现与性能对照。
> 两边结果不一致时以 C++ 为准（重建与配准见 `applications/reconstruction_cpp`）。

此目录保存 MATLAB 版结构光标定、单组重建、旋转配准和平台外参脚本，可用作独立工作流及 C++ 结果对照。各脚本从自身位置解析默认路径；修改前先确认输入数据和相机参数对应同一台相机、同一图像尺寸。

## 主要脚本

| 脚本 | 用途 | 默认输入/输出 |
| --- | --- | --- |
| depth_phase_calibration.m | 从多个已知深度平面的结构光图像生成逐像素相位—深度映射 | 输入 image_saved/phase_to_depth；输出 depth_results |
| dephase_onegroup.m | 解码一组结构光图像并保存相位结果 | 默认输入 image_saved/group_1；输出 onegroup_depth_result |
| reconstruction.m | 将单组相位映射为相机坐标系点云 | 输入 onegroup_depth_result/phase_results.mat；输出 reconstruction_results |
| reconstruction_ICP.m | 逐组重建并执行旋转扫描 ICP 配准与融合 | 默认输入 image_saved/rotary_objects/david；输出 reconstruction_results/rotary_icp |
| reconstruction_ICP_unconstrained.m | 自由 ICP 旋转扫描对照版本 | 默认输入 image_saved/rotary_scan；输出 reconstruction_results/rotary_icp_unconstrained |
| reconstruction_extrinsics.m | 使用已标定映射重建并检查外参数据 | 输出 reconstruction_results |
| calibrate_platform_from_checkerboard.m | 从棋盘格照片估计平台到相机的外参 | 输入 image_saved/cam_calib |
| detect_apriltag.m、detect_circle_markers.m | 旋转扫描标记检测与姿态分析 | 输入路径在脚本开头配置 |

完整文件列表还包括角点检测、有效区域绘制和检查脚本。每个脚本开头的路径和参数是当前默认配置；要处理其他对象或扫描，请在那里修改输入目录，或按脚本支持的方式传入参数。

## 标定与运行顺序

1. 将相机标定对象 cameraParams.mat 放在本目录，并准备 image_saved/phase_to_depth 下的标定图像。
2. 运行 depth_phase_calibration.m，检查标定完成标记和拟合误差，生成 depth_results/depth_calibration.mat。
3. 运行 dephase_onegroup.m 生成单组绝对相位；再运行 reconstruction.m 检查深度范围和点云。
4. 运行 reconstruction_ICP.m 对旋转扫描组进行重建、配准和融合；先确认各组目录、标定矩阵及相机参数匹配。
5. 修改扫描对象时，优先复制或另存输出目录，避免覆盖早期 MATLAB 对照结果。

脚本从 MATLAB 文件位置解析项目目录，不要求先切换工作目录。示例：

~~~matlab
run('applications/reconstruction_matlab/depth_phase_calibration.m');
run('applications/reconstruction_matlab/dephase_onegroup.m');
run('applications/reconstruction_matlab/reconstruction.m');
~~~

## 依赖和结果

脚本依赖 MATLAB 的图像处理、相机标定及点云处理功能；AprilTag 检测脚本还要求当前 MATLAB 安装提供对应的检测函数。具体工具箱需求取决于运行的脚本，缺失函数时检查 MathWorks 工具箱安装和版本。

深度、相位及点云尺寸以毫米为主。输出包括 MAT、PLY、CSV 和图像诊断文件，通常较大且由 .gitignore 排除。运行前确认目录有足够空间，并保留原始输入图像。

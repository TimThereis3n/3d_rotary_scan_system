# 应用模块

应用代码位于本目录；采集图像及离线数据位于 image_saved。各程序按用途单独配置，厂商 SDK、Qt、PCL 和 MATLAB 依赖并不完全相同。

| 子目录 | 用途 | 文档 |
| --- | --- | --- |
| static_scan | 采集一组结构光图像，用于静态目标或流程验证 | [README](static_scan/README.md) |
| rotary_scan | 旋转台多视角采集、在线进程编排和逐组处理 | [README](rotary_scan/README.md) |
| reconstruction_cpp | C++ 相位解码、深度计算、点云处理、ICP 和融合 | [README](reconstruction_cpp/README.md) |
| reconstruction_gui | Qt 桌面界面、硬件控制、参数写入、任务进度和点云预览 | [README](reconstruction_gui/README.md) |
| reconstruction_matlab | 标定、MATLAB 单组点云、旋转重建和算法对照 | [README](reconstruction_matlab/README.md) |
| image_saved | 相机图像、结构光标定集和本地扫描输入 | [README](image_saved/README.md) |

## 数据流

当前主线结构光方案为 T16 五位半周期编码，单组 16 张图（黑白参考 2、5 位 Gray 正码 5、5 位反码 5、四步相移 4），采集时需显式指定 `--pattern-set t16-gc5`。旧 T40 方案为 6 位 Gray、单组 18 张，`--pattern-set legacy18` 为采集程序默认值，仅用于回放历史数据。static_scan 用于单组采集；rotary_scan 负责多姿态采集；online_scan 在采集期间启动后端逐组重建，并在满足条件后进行增量注册。GUI 将参数和输出路径传递给对应后端。MATLAB 脚本是最初的算法验证与标定跳板，现仅作参考实现和性能对照，与 C++ 结果不一致时以 C++ 为准。

构建输出目录和采集结果均为本地生成数据。运行命令前先阅读目标模块文档，确认参数、输出目录以及是否会访问硬件。

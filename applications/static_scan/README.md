# 静态结构光采集

static_scan 连接相机与 DLP 投影仪，播放一轮结构光图案并保存一组图像。默认输出在 image_saved/static_scan/group_1；可通过 --output 指定本地输出根目录。

本模块的图案表固定为旧 T40 方案：黑场、白场、6 位 Gray 正码、6 位反码和 4 步相移，共 18 张。该方案仅用于采集和回放历史数据，不是当前主线。当前主线的 T16 五位半周期方案每组 16 张，由实现在 `applications/PST16_CyclicGC/cpp/capture_once.cpp` 的单组采集程序负责（`--gray-bits 5`）；多姿态采集见 `applications/rotary_scan`。

## 构建

在仓库根目录执行：

~~~powershell
cmake -S applications/static_scan -B applications/static_scan/build
cmake --build applications/static_scan/build --config Release
~~~

程序依赖 CAMERACtrl、DLP3010Ctrl、Basler Pylon、OpenCV 和 Cypress USB-Serial 运行库。构建会在可用时复制相关 DLL 到程序输出目录；厂商 SDK 和本地驱动文件需按驱动 README 准备。不要把 SDK 安装包或运行库复制进源码提交。

## 命令行

先用不连接设备的帮助查询参数：

~~~powershell
applications/static_scan/build/Release/static_scan.exe --help
~~~

实际采集示例：

~~~powershell
applications/static_scan/build/Release/static_scan.exe --output applications/image_saved/static_objects/run_01 --exposure-us 80000 --trigger-source line3 --led-ma 305
~~~

支持的选项：

| 选项 | 说明 |
| --- | --- |
| --output DIR | 输出根目录，默认 image_saved/static_scan |
| --cancel-file FILE | 文件出现后在当前相机批次结束时请求停止 |
| --exposure-us US | 曝光时间，范围 1–1,000,000 微秒 |
| --trigger-source line1\|line3\|line4 | 外部触发输入，默认 line3 |
| --led-ma MA | RGB 通道目标电流，范围 305–2500 mA |
| --diagnose-i2c | 执行 DLP 只读 I2C 诊断；会连接投影仪 |
| --help、-h | 打印帮助并退出 |

一次采集会建立 group_1 并写入黑场、白场、Gray 编码及反码、相移图像。请确认实际投影触发线与相机设置一致。采集命令会访问硬件；先安装相机驱动、连接投影仪并停止其他占用设备的软件，再运行。

软件参数验证或成功编译不等于完成了设备采集验收。真实采集需要现场检查图像顺序、曝光、触发同步和输出文件。

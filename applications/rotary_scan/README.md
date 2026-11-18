# 旋转与俯仰采集

`online_scan --cancel-file FILE` 将停止标记传给采集和重建端：真实采集完成当前组后按既有流程释放设备，不执行扫描回程；后台 ICP 中断，排队重建取消，不继续最终融合。加载标定期间收到停止则不启动采集。离线回放同样支持停止，组间等待每 50 ms 检查一次，不继续发布剩余组。本机旧 David 图像回放验证了父子进程完整退出，未进行硬件停止实测。

共 24 组，每组 16 张结构光图像（T16 五位半周期：黑场、白场、5 位 Gray 正码、5 位反码、4 步相移）。采集时须显式指定 `--pattern-set t16-gc5`；程序默认的 `legacy18` 为旧 T40 方案（6 位 Gray、18 张），只用于回放历史数据。控制板当前报告的水平位是 90°；采集顺序如下，角度是直接发送给摆臂的 B 字节。

| 方位 | 组号 | 摆臂机械角顺序 |
| --- | --- | --- |
| 1 | 001–003 | 90° → 105° → 75° |
| 2 | 004–006 | 75° → 90° → 105° |
| 3 | 007–009 | 105° → 90° → 75° |
| 4 | 010–012 | 75° → 90° → 105° |
| 5 | 013–015 | 105° → 90° → 75° |
| 6 | 016–018 | 75° → 90° → 105° |
| 7 | 019–021 | 105° → 90° → 75° |
| 8 | 022–024 | 75° → 90° → 105° |

方位之间保持摆臂不动，PAN 执行一次步进；共 7 次，每次使用 `+75 / 400 ms`，相邻方位约 45°。采集全部成功后先把摆臂回到 90°，再额外以 `+75 / 400 ms` 正向转动约 45°补齐一整圈，随后以 `-100 / 3000 ms` 一次性反向转动约 370°，等待 100 ms 后以 `+50 / 240 ms` 正向修正约 10°。不在回程中拍照。异常结束时发送 PAN 停止和摆臂水平命令，不盲目执行回程。

## 参数与回滚记录

- 旧 20 组方案在已跟踪源码中的参数：`kPanSpeed=50`、`kWaitMs=250`，第一组原位拍摄、随后移动 19 次，旧水平设置为 `TILT_HOME_PWM=750`。这是源码记录，不能据此保证当前硬件上的实测角度。
- 当前采集正转参数：`kPanSpeed=75`、`kWaitMs=400`。当前回程参数为一次 `-100`、`3000 ms`，再一次 `+50`、`240 ms`。
- PAN 是开环速度轴，负速度反向，零速度停止。摆臂仍为 180°位置舵机。
- 固件 `Usart_Control` 中 B 字节经 `Target2=B*1000; Target2=Target2/180+250` 转换为 PWM；当前水平 90° 对应 PWM 750。当前安装方向为较大的 B 值向俯方向：俯角 15° 使用 105°，仰角 15° 使用 75°。
- 七次正向步进覆盖约 315°，形成八个不同方位。最后采完摆臂先回 90°，再补转一次约 45°，然后执行约 370°反转和约 10°正向修正；PAN 为开环控制，实际回位仍可能有误差。

修改 `main.cpp` 中的 `kPanSpeed`、`kWaitMs` 可更改默认值，也可以运行时传入 `--pan-speed S --pan-ms MS`，无需重新编译。`--return-steps N` 可调整反转命令次数，当前默认 1；非零时反转后正转 1 步，设为 0 禁用全部 PAN 回程动作。

回程常量为 `kReturnPanSpeed=-100`、`kReturnWaitMs=3000`、`kReturnForwardPanSpeed=50`、`kReturnForwardWaitMs=240` 和 `kReturnForwardDelayMs=100`。回程不使用采集阶段的稳定等待时间，仍发送停止帧。时间是软件请求值，串口传输与系统调度也会产生延迟。

## 编译与检查

使用现有的 Visual Studio 2022 / MSVC x64 Release 工程，保留唯一的 `build` 目录。在本目录执行：

```powershell
cmake -S . -B build
if ($LASTEXITCODE -eq 0) { cmake --build build --config Release --target rotary_scan online_scan }
if ($LASTEXITCODE -eq 0) { .\build\Release\rotary_scan.exe --dry-run }
```

`--dry-run` 只校验并打印计划，不连接相机、投影仪或平台，不写采集文件。必须先确认本次编译成功，不能用旧 exe 的输出验证新逻辑。

这些命令用于复用本模块已有的 CMake build 目录。若是首次配置，请先按本机 Visual Studio、Windows SDK、Pylon、OpenCV 与 Cypress SDK 安装位置补齐依赖配置；不要为绕过缺失依赖而更换项目工具链。构建与 dry-run 不会验证真实硬件采集。

## 真实采集与输出

编译成功且参数经实测确认后，在本目录运行，指定新的输出目录：

```powershell
.\build\Release\rotary_scan.exe --output ..\image_saved\rotary_scan_tilt
```

不要直接运行此命令作软件验证，它会连接并控制真实硬件。若输出目录内已有 `group_*`，程序拒绝开始，避免覆盖或混合旧扫描。

输出包括 `group_001` 至 `group_024`，以及 `capture_schedule.csv`（计划）、`capture_parameters.txt`（参数与旧版记录）、`capture_events.csv`（逐组采集和回程命令记录）。事件记录表示命令和图像保存状态，不是机械位置反馈。

## 演示投影模式

使用 `--demo` 可以只连接 DLP 投影仪和旋转平台，完全跳过相机初始化、触发和 BMP 写盘。程序仍按 24 组的俯仰与旋转动作运行，在每个姿态播放一轮结构光图案并等待约 2.5 秒，适合现场演示或打开相机自行观察投影覆盖情况。示例：

```powershell
.\build\Release\rotary_scan.exe --demo --port COM3 --output ..\image_saved\rotary_demo
```

演示模式会写入 `capture_schedule.csv`、`capture_parameters.txt` 和 `capture_events.csv`，不会创建 `group_*` 图像目录；结束时仍执行正常的 PAN 回程动作。若只想检查动作计划而不连接任何硬件，使用 `--dry-run`。

## 边拍边重建

`online_scan` 默认启动 24 组硬件采集（8 方位、75/90/105°），向 `rotary_scan` 传入正转 `75 / 400 ms`，向重建端传入 `--expected-groups 24`。采完回水平、额外正转和回程由同一个 `rotary_scan` 流程执行，演示模式也复用此动作。运行：

```powershell
.\build\Release\online_scan.exe
```

默认串口为 COM3。离线回放旧 18 组数据时需显式传入 `--groups 18`。重建端通过 `capture_schedule.csv` 的方位数量计算名义水平角：6 方位为 60°、8 方位为 45°；俯仰角仍直接读取计划。需要同时重新编译 `reconstruction_cpp`，不能沿用硬编码 60°的旧 exe。

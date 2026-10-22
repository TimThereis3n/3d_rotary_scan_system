# PLATFORMCtrl（360°底部连续旋转云台 + 180°摆臂）

当前固件的 A 轴是 360°连续旋转舵机，不能进行绝对角度定位。串口帧中的第 3 个字节是有符号 8 位速度命令，主机可发送范围为 `-127..127`：

```text
0       停止
1..127  正向旋转，数值越大速度越高
0xFF..0x81  反向旋转，对应 -1..-127
```

第 4 个字节是 B 轴摆臂角度，固件限制在 `9..171°`，通常使用 `135°`。底部旋转没有 `PAN_MIN`、`PAN_MAX` 或 `PAN_CENTER`，也没有“转到某个 Pan 角度”的 API。扫描程序必须使用速度和时间控制，并自行标定每一步的实际角度。

## 帧格式

```text
FF FE A B 00 00 00 00 00 BCC
```

其中 `BCC` 是第 3 到第 9 字节的异或值。例：停止旋转、摆臂 135°：

```text
FF FE 00 87 00 00 00 00 00 87
```

## API

```cpp
bool init(const std::string& port, int baudrate = 115200,
          bool resetOnInit = true);
void close();
void setPanSpeed(int speed, uint8_t tilt = TILT_CENTER);
void setPanSpeedPwm(int speed, int tiltPwm);
void stopPan(int tiltPwm = TILT_HOME_PWM);
void setTiltAngle(uint8_t angle);
void reset();
```

`reset()` 发送 PAN 速度 0 并将摆臂保持在校准的 750 PWM 位置

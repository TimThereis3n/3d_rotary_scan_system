# DHPositionPlatformCtrl

位移台（DH 系列电动位移台，控制器型号 GCD040101M）串口控制驱动模块。

## 模块用途

该文件夹封装了上位机通过**串口**控制大恒光电系列产品 GCD040101M 位移台控制器的功能，主要包括：

- 打开/关闭串口（波特率 9600，8 数据位，无校验，1 停止位）；
- 按控制器协议组帧发送移动指令（移动距离、速度、方向、启动）。

本模块只负责**指令下发**，不含 UI，由上层业务程序直接以库的方式调用。

## 目录结构

```
DHPositionPlatformCtrl/
├── CMakeLists.txt        # CMake 构建脚本（生成静态库 dh_platform_core）
├── README.md
├── include/
│   └── platform.h        # GCD040101M 类声明
└── src/
    └── platform.cpp      # GCD040101M 类实现
```

## 通信参数

| 参数     | 取值                          |
| -------- | ----------------------------- |
| 波特率   | 9600                          |
| 数据位   | 8                             |
| 校验位   | 无                            |
| 停止位   | 1                             |
| 数据帧长 | 10 字节固定                   |

端口号（如 `COM3`）不是写死在本模块内的，由调用方通过 `Open()` 传入。请以 Windows 设备管理器中该 USB 转串口实际枚举出的 COM 口为准。

## 构建

```bash
cmake -S . -B build
cmake --build build
```

生成的静态库目标名为 `dh_platform_core`，头文件目录为 `include/`。应用层只需链接该库并 include `platform.h`。

## API 说明

### `bool GCD040101M::Open(const std::string& port)`

打开指定串口。成功返回 `true`，失败返回 `false`（例如端口号不存在或被占用）。

### `void GCD040101M::Close()`

关闭已打开的串口。

### `bool GCD040101M::Move(uint8_t deviceID, uint16_t speed, uint16_t distance, bool direction)`

下发一次移动指令序列，内部依次发送：设置距离 → 设置速度 → 设置方向 → 启动（每帧间隔 100 ms）。

- `deviceID`：控制器设备 ID（下位机地址）；
- `speed`：速度值，写入速度帧参数位；
- `distance`：移动距离（协议值），实际行程 mm = `distance × 20 × 0.065`；
- `direction`：`true` 为正方向，`false` 为反方向。

任一帧发送失败立即返回 `false`。

> 为兼容旧代码，另提供重载 `bool Move(uint8_t deviceID, uint16_t speed, bool direction)`，其距离取默认值 `0x14`。

## API 调用示例

```cpp
#include "platform.h"

int main()
{
    GCD040101M stage;

    // 1. 打开串口（端口号以设备管理器为准，例如 COM3）
    if (!stage.Open("COM3"))
    {
        std::cerr << "打开串口失败" << std::endl;
        return -1;
    }

    // 2. 控制位移台动作：速度、距离、方向均可配置
    uint8_t  deviceID = 0x01;   // 控制器设备 ID
    uint16_t speed    = 5;      // 速度值
    uint16_t distance = 0x14;   // 移动距离协议值（0x14*20*0.065 ≈ 26 mm）
    bool     dir      = true;   // true=正方向, false=反方向

    if (!stage.Move(deviceID, speed, distance, dir))
    {
        std::cerr << "指令发送失败" << std::endl;
        stage.Close();
        return -1;
    }

    // 3. 使用完毕关闭串口
    stage.Close();
    return 0;
}
```

## 注意事项

- 本驱动代码基于 **Windows 串口 API**（`CreateFileA`/`WriteFile` 等），仅在 Windows 下编译运行。
- 调用 `Move()` 前必须确保 `Open()` 成功，且发送期间不要拔插 USB 线。
- 帧中各参数位只占 1 字节，`speed`/`distance` 取值不宜超过 255（0xFF），否则会被截断。
- 实际行程还受控制器侧行程设置影响，详见位移台/控制器随附手册。

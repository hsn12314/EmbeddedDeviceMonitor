# EmbeddedDeviceMonitor

在 STM32F103 上以 50 Hz 监测设备运动。当运动超过阈值时，固件把触发前后各 100 条六轴样本保存到 SPI NOR Flash。Windows 上的 EDM Studio 提供实时曲线、历史事件和运行诊断，也可导出 CSV。

<!-- 实物照片：加入 docs/images/hardware.jpg 后，在此展示带接线的整机照片。 -->
<!-- 软件截图：加入 docs/images/studio-live.png 和 docs/images/studio-event.png 后，在此展示真实实时曲线和事件波形。 -->
![EDM Studio 实时监测](images/studio-live.png)
## 快速开始

- **只使用上位机**。解压 `EDM-Studio-Windows.zip`，双击 `EDM Studio.exe`。连接 CH340 后选择 Windows 分配的 COM 端口。实时页可切换 10、30 或 60 秒窗口，历史页可检查并导出事件。
- **从源码启动上位机**。安装 Windows Python 3.14（含 Tcl/Tk）与 MinGW-w64，在仓库根目录执行 `powershell -File scripts/build-host.ps1`，然后双击 `host/Launch-EDM-Studio.bat`。
- **构建固件**。安装 Keil MDK、ARMCC 5.05 update 1、`Keil.STM32F1xx_DFP 2.3.0` 和 `ARM.CMSIS 4.5.0`，在 µVision 打开 `MDK-ARM/EmbeddedDeviceMonitor.uvprojx` 并重建。也可执行 `powershell -File scripts/rebuild.ps1 -Keil <UV4.exe 的路径>`。构建脚本仅生成固件，下载方法见[接线与启动](HARDWARE.md)。

硬件使用 STM32F103C8T6、MPU6500、I²C OLED、W25Q80、热敏模块、光敏模块、2 kΩ 电位器、CH340 和 ST-Link。I²C 用 PB6/PB7，SPI 用 PA4–PA7，ADC 用 PA0–PA2，串口用 PA9/PA10。各引脚与电压见[接线表](HARDWARE.md#接线)。

## 数据流

```mermaid
flowchart LR
    Sensors["MPU6500 和 ADC"] --> Sensor["Sensor · 50 Hz"]
    Sensor -->|"触发前后各 100 条"| Storage["Storage"]
    Storage --> NOR["W25Q80"]
    Sensor --> UI["UI"]
    Storage -->|"历史记录"| UI
    UI --> Board["OLED / LED"]
    UI <-->|"UART DMA · 115200 8N1"| Studio["C++ 串口服务 / EDM Studio"]
```

温度依据已配置的 NTC 参数估算，光照依据明暗参考点显示百分比。Flash 每条事件独占一个扇区，CRC32 和最后写入的提交标记用于启动扫描与历史读取校验。确认日志分区可用并启用记录后，断开电脑仍可记录；复位后须重新授权。见[系统设计](DESIGN.md)。

## 实测

| 项目 | 结果 |
| --- | --- |
| 综合稳定性 | 1800.066 s 收到 90,015 帧，序列缺口 0，窗口内最长采样间隔 22 ms |
| 实际运动 | 事件 22、23 各 200 条。实板观察到 OLED、LED 随报警变化 |
| 断电恢复 | 已提交的事件 23 在物理断电前后导出的 CSV 字节一致 |
| 看门狗 | 受控暂停采集任务后发生 IWDG 复位，三任务恢复，事件 21 再次校验通过 |

稳定性测试期间只执行了有限的 Flash 追加。测试负载、累计错误、原始样本和复现方法见[测试记录](TEST.md)。

## 目录与限制

| 路径 | 内容 |
| --- | --- |
| `Core/`、`MDK-ARM/`、`EmbeddedDeviceMonitor.ioc` | 固件、Keil 和 CubeMX 配置 |
| `Drivers/`、`Middlewares/` | HAL、CMSIS 和 FreeRTOS |
| `host/` | C++ 串口程序与 Python/Tk EDM Studio |
| `scripts/`、`tests/`、`docs/` | 构建与测试、设计与实验数据 |

温度绝对精度尚待标定，主机的温光配置尚未同步到 STM32，事件文件目前只保存六轴和时间戳。后续优先复查 I²C 偶发错误、冲击时的量程饱和与写入途中物理断电，再考虑扩展温光事件。[已知限制](TEST.md#已知限制) · [Windows 打包](WINDOWS.md) · [许可证](LICENSING.md)


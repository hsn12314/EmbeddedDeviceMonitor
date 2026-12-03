# 接线与实板启动

## 接线

| 模块 | STM32F103C8T6 |
| --- | --- |
| 板载 LED | PC13 |
| MPU6500、OLED | PB6 SCL、PB7 SDA。当前 MPU6500 地址 `0x68`，`WHO_AM_I=0x70`；OLED 探测 `0x3C/0x3D` |
| W25Q80 | PA4 CS、PA5 SCK、PA6 MISO、PA7 MOSI。JEDEC ID `EF 40 14`，1 MiB |
| 热敏、光敏、电位器 | PA0、PA1、PA2。电位器为 2 kΩ |
| CH340 | PA9 TX 接适配器 RX，PA10 RX 接适配器 TX；115200、8N1 |
| ST-Link | PA13 SWDIO、PA14 SWCLK、GND，按探针要求接目标参考电压 |

所有模块与板卡共地。MCU 侧使用 3.3 V 逻辑，确保 ADC 模块输出在 0–3.3 V 之间。确认 I²C 模块上拉至 3.3 V。PB11 预留，目前保持断开。

## 启动与记录

1. 在 Keil 重建后选择 ST-Link 与 STM32F103 内部 Flash 算法，确认目标再下载。CubeMX 再生成使用项目指定的 STM32CubeF1 固件包，并复核 USER CODE、Keil 编译单元和 DMA 中断配置。
2. 开启 EDM Studio，选实际端口。首次运行先查看系统诊断、实时数据和已有事件；写入授权默认关闭。CLI 可用 `host/edm.exe COM3 snapshot`、`host/edm.exe COM3 list`，使用时先断开 Studio。
3. 只有在确认 `0x000000–0x00FFFF` 专用于本项目并备份需保留的事件后，才在 Studio 中允许事件保存。固件复查每个槽，未知或损坏的数据会阻止授权；连续运行满槽后会回收最旧的有效记录。末扇区 `0x0FF000–0x0FFFFF` 是单独的自检保留区。
4. 静置至少两秒后移动传感器，观察 LED 与 OLED。捕获完成后在历史页查看来源、CRC 状态和 200 条样本。需要验证独立运行时，在授权后关闭串口，保持供电，触发后再连接查询。需要验证物理断电时，先导出已提交记录、记录切电阶段，通电后只读导出比较。

## 校准

在 Studio 校准页填入实际的 NTC 接法、固定电阻、R25 和 B 值。缺少这些资料时显示未配置。可用参考温度做单点偏移；相对光照需要在既定安装位置采集明暗端点。独立 OLED 读取固件内参数，见 `Core/Inc/app_config.h`。

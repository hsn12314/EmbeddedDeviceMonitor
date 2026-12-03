# 许可证与来源

## 随源码保留的第三方组件

| 组件 | 许可证和声明 |
| --- | --- |
| STM32F1 HAL/LL | BSD-3-Clause。保留组件内声明，并附 [ST 的完整许可文本](licenses/STM32F1-HAL-BSD-3-Clause.txt)。 |
| Arm CMSIS | Apache-2.0。保留 [CMSIS 许可证](../Drivers/CMSIS/LICENSE.txt) 及文件内声明。未使用的 CMSIS DSP 预编译归档不随源码发布。 |
| STM32F1 CMSIS Device、设备启动模板 | Apache-2.0。保留 [设备组件说明](../Drivers/CMSIS/Device/ST/STM32F1xx/LICENSE.txt)、CMSIS 的 Apache 2.0 正文和模板版权头。检查原始 STM32CubeF1 包随附条件。 |
| FreeRTOS 内核与移植文件 | MIT。保留 [FreeRTOS 许可证](../Middlewares/Third_Party/FreeRTOS/Source/LICENSE) 和版权头。 |
| FreeRTOS CMSIS-RTOS V1 适配层 | 文件头含 Arm 与 ST 的 BSD 三条款式声明，保留在 [cmsis_os.c](../Middlewares/Third_Party/FreeRTOS/Source/CMSIS_RTOS/cmsis_os.c) 和配对头文件中。 |
| CubeMX 生成的工程和初始化模板 | 保留 ST 原始版权头与 USER CODE 标记。模板及自填代码的授权范围分别核对。 |

上游资料见 [STM32CubeF1 组件许可声明](https://github.com/STMicroelectronics/STM32CubeF1/blob/v1.8.7/LICENSE.md)、[STM32CubeF1 分发声明](https://github.com/STMicroelectronics/STM32CubeF1/blob/v1.8.7/version-license.txt) 和 [STM32F1 CMSIS Device](https://github.com/STMicroelectronics/cmsis-device-f1)。Keil、ARMCC、STM32CubeProgrammer、ST-Link/CH340 驱动及本机软件包由使用者自行安装。

## Windows ZIP

ZIP 内的 `licenses/` 包含 CPython、Tcl/Tk、zlib、MinGW-w64 和 GCC 运行时的条款。PyInstaller 启动器适用其打包例外，Microsoft 运行时按 CPython 分发条款用于 Windows。([PyInstaller 许可说明](https://pyinstaller.org/en/stable/license.html)，[GCC Runtime Library Exception](https://www.gnu.org/licenses/gcc-exception.html))

## 公开前确认

- 确认自研 C/C++、Python、脚本、文档及图标的实际权利人、版权年份、公开署名和可授权范围，再添加正式 MIT 许可。
- 核对原始 STM32CubeF1/CubeMX 安装包中的适用条款，尤其是含 ST 模板与自研代码混合的文件。保留第三方声明。
- 确认真实实验 CSV、照片和截图可公开。后续图片检查可识别人员、设备编号和位置元数据。

当前候选没有为自研内容授予 MIT 许可。

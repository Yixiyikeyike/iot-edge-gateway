# Third-Party Notices

本项目原创代码使用 [MIT License](LICENSE)。本文件列出仓库中包含或依赖的第三方组件及其许可证；第三方组件仍受各自许可证约束，本仓库的 MIT License 不适用于这些组件。

## 1. 仓库中直接包含的第三方文件

| 仓库路径 | 来源 | 许可证 | 版权 |
|---|---|---|---|
| `stm32-sensor/Core/Src/startup_stm32f103xb.s` | STM32CubeF1，CMSIS Device 启动文件 | Apache License 2.0 | ARM Limited / STMicroelectronics |
| `stm32-sensor/Core/Src/system_stm32f1xx.c` | STM32CubeF1，CMSIS Device 系统文件 | Apache License 2.0 | STMicroelectronics |
| `stm32-sensor/Core/Inc/stm32f1xx_hal_conf.h` | STM32CubeF1，STM32F1 HAL 配置模板 | BSD-3-Clause | STMicroelectronics |

这些文件中保留了原始的 STMicroelectronics 版权声明。STMicroelectronics 的官方组件许可证对照表见
[third_party/STM32CubeF1/LICENSE.md](third_party/STM32CubeF1/LICENSE.md)；
Apache-2.0 和 BSD-3-Clause 的完整文本分别见
[third_party/STM32CubeF1/LICENSE-APACHE-2.0.txt](third_party/STM32CubeF1/LICENSE-APACHE-2.0.txt) 和
[third_party/STM32CubeF1/LICENSE-BSD-3-Clause.txt](third_party/STM32CubeF1/LICENSE-BSD-3-Clause.txt)。

> `stm32-sensor/ld/STM32F103XB_FLASH.ld` 是本项目针对 STM32F103C8（64 KB Flash / 20 KB RAM）重新编写的链接脚本，
> 不属于上述第三方文件；仓库中不包含 Ac6/System Workbench 的链接脚本。

## 2. 构建/运行依赖（未随仓库分发源码或二进制）

以下是项目编译或运行时依赖的组件。它们没有作为源码或预编译二进制放入本仓库（需要由使用者单独安装），
因此使用者需要自行遵守对应许可证：

| 组件 | 用途 | 许可证 | 项目地址 |
|---|---|---|---|
| Eclipse Paho MQTT C | 网关 C 程序 MQTT 客户端 | EPL-2.0 OR EDL-1.0 | <https://github.com/eclipse-paho/paho.mqtt.c> |
| Eclipse Paho MQTT Python | 服务器/模拟设备/PC 桥接的 MQTT 客户端 | EPL-2.0 OR EDL-1.0 | <https://github.com/eclipse-paho/paho.mqtt.python> |
| Eclipse Mosquitto | MQTT broker | EPL-2.0 OR BSD-3-Clause (EDL-1.0) | <https://github.com/eclipse/mosquitto> |
| cJSON | 网关 JSON 解析/生成 | MIT | <https://github.com/DaveGamble/cJSON> |
| SQLite | 网关/服务器本地存储 | Public Domain | <https://www.sqlite.org/copyright.html> |
| Qt 6 | Qt 上位机框架（Qt Widgets / Network） | LGPL-3.0 / GPL-3.0 / 商业许可，按 Qt 模块和使用方式 | <https://www.qt.io/licensing/> |
| Python 3 | 服务器、桥接脚本、模拟器 | PSF-2.0 | <https://www.python.org/psf/license/> |
| STM32CubeF1 | STM32F1 HAL / CMSIS 固件包 | HAL: BSD-3-Clause；CMSIS: Apache-2.0 | <https://github.com/STMicroelectronics/STM32CubeF1> |
| Buildroot | 构建 ARM Linux 根文件系统 | GPL-2.0-or-later | <https://buildroot.org/> |
| Linux kernel | QEMU 中的 ARM Linux 内核 | GPL-2.0 | <https://www.kernel.org/> |
| arm-none-eabi GCC / newlib | STM32 交叉编译工具链 | GPL/LGPL 等，含运行时库例外，以工具链发行版为准 | <https://developer.arm.com/downloads/-/arm-gnu-toolchain-downloads> |

## 3. 说明

- `mqtt-http-server/deploy/mosquitto-lan.conf`、`edge-gateway/config/gateway.conf` 等项目配置文件为本项目编写，
  不包含 Mosquitto 等项目的源码；
- 本项目没有在仓库中分发 Qt DLL、Buildroot 镜像、Linux 内核、STM32 HAL 二进制或 Mosquitto 二进制；
- 如果你将本项目编译成二进制并对外分发，请同时遵守上述依赖的许可证要求（例如附带许可证文本、提供对应源码或源码获取方式等）；
- 本文件用于项目归属说明，不构成法律意见。

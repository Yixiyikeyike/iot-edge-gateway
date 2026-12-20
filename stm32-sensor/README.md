# STM32 真实温度检测节点（HAL 库）

![Qt 上位机显示真实 STM32 温度节点](../docs/screenshots/real-stm32-node.png)

一个跑在 STM32F103C8T6 上的真实温度采集节点：

- **PA2（ADC1_IN2）** 采集热敏电阻模块的 AO 模拟电压，按 NTC B 值公式换算成摄氏度
- **OLED（0.96 寸 SSD1306，软件 I2C）** 实时显示温度、ADC 原始值、电压、电阻
- **USART1（PA9/PA10，115200 8N1）** 每秒输出一行 JSON
- PC 上的 `bridge/bridge_mqtt.py` 把串口 JSON 转成 MQTT，发到
  `sensor/stm32-real-01/data`，接入现有网关 → 服务器 → Qt 上位机链路

> 这是"真实设备"部分；压测时用的 `sensor_sim` 只是软件模拟。两者报文格式对齐，
> 网关不需要任何改动（`device/temp/humi` 三个字段）。

## 1. 接线

### 接线

| STM32 引脚 | 接到 | 说明 |
|---|---|---|
| **PA2** | 热敏电阻模块 **AO** | ADC1_IN2 模拟输入 |
| **PA9** | USB-TTL 的 **RXD** | USART1_TX |
| **PA10** | USB-TTL 的 **TXD** | USART1_RX（本程序暂不使用） |
| **PB6** | OLED 的 **GND** | 用 GPIO 当屏幕地（**建议改接 GND**） |
| **PB7** | OLED 的 **VCC** | 用 GPIO 当屏幕电源（**建议改接 3.3V**） |
| **PB8** | OLED 的 **SCL** | 软件 I2C |
| **PB9** | OLED 的 **SDA** | 软件 I2C |
| **PA13/PA14** | ST-Link SWDIO/SWCLK | 烧录/调试 |
| **PC13** | 板载 LED | 每秒翻转一次，作为心跳 |

### 还必须确认的公共连接

| 连接 | 说明 |
|---|---|
| 热敏模块 VCC / GND | **接 3.3V 和 GND**（不要接 5V，AO 会超过 PA2 的 3.6V 上限） |
| USB-TTL 的 GND | 必须和开发板 GND 相连，否则串口没有参考地 |
| USB-TTL 的 VCC | **不要和 ST-Link 的 3.3V 同时接**，避免两个电源互相灌电流 |
| USB-TTL 电平 | 用 3.3V 档；如果只支持 5V，PA9/PA10 虽为 FT 引脚，也不建议长期 5V |
| ST-Link | 3.3V 供电能力有限；OLED + 传感器大约 20~40mA，若屏幕闪烁/不亮，改外部 3.3V 或 USB 供电 |
| BOOT0 | 接 GND（从 Flash 启动） |

## 2. 硬件问题与建议（重要）

### 2.1 OLED 的 VCC/GND 接在 PB6/PB7 上

固件启动时会先把 **PB6 拉低、PB7 拉高**，再初始化 OLED，所以**这种接法也能工作**；
但这不是推荐接法：

- STM32 GPIO 单脚绝对最大 25mA，OLED 模块典型 10~25mA，加上模块上拉电阻，余量很小；
- 上电复位期间 PB6/PB7 处于浮空输入，屏幕会经历"先没电、再上电"，某些 OLED 模块
  可能初始化失败或花屏；
- 屏幕地线走 GPIO，纹波会直接影响 I2C 波形。
- 当前这样接只是因为面包板结构限制，整个节点的电路较为轻量所以没用PCB打板

**建议**：把 OLED 的 GND 接到开发板 GND，VCC 接到 3.3V；PB6/PB7 空出来。
固件里 `OLED_POWER_FROM_GPIO` 保持 1 也没有副作用（这两个脚只是空输出），
或者改成 0 更干净。

### 2.2 热敏电阻模块的 AO 电压

原理图是 `VCC--10K--AO--NTC--GND`：

```
V_AO = VCC * R_ntc / (10K + R_ntc)
R_ntc = 10K * V_AO / (VCC - V_AO)
```

- **必须用 3.3V 给模块供电**：如果接 5V，AO 最高接近 5V，会超过 PA2 的 ADC 输入上限（约 3.6V）；
- 常温 25℃（NTC=10K）时 AO ≈ 1.65V，ADC 约 2048；
- 温度升高 → NTC 阻值下降 → AO 电压下降；如果读数方向相反，说明模块上的热敏电阻和
  10K 电阻位置和常见版本不同，需要把公式反过来（或者板子元件装反/焊错）；
- 模块带 LM393 比较器，但 **AO 是电阻分压直接输出**，不是比较器输出；ADC 采样时间
  已设成最长的 239.5 周期，适配它约 5K 的输出阻抗；
- DO 不用接。

### 2.3 显示屏型号

固件使用 **SSD1306 128×64、I2C 地址 0x3C**，引脚顺序按 GND/VCC/SCL/SDA。
如果显示屏是：
- **1.3 寸 SH1106**：初始化命令和列偏移不同，可能只亮一部分/花屏，需要换驱动；
- **SPI 版**：只有 SCL/SDA 不够（还需要 CS/DC/RES），不能用这份代码；
- 地址是 0x3D：把 `oled.c` 里 `OLED_I2C_ADDR` 从 `0x78` 改成 `0x7A`。

### 2.4 引脚复用

| 引脚 | 复用 | 是否冲突 |
|---|---|---|
| PA2 | ADC1_IN2 / USART2_TX | 用 ADC，不冲突 |
| PA9/PA10 | USART1_TX/RX | 正确，接 USB-TTL |
| PB6/PB7 | I2C1_SCL/SDA（默认） | 本程序当普通 GPIO 用，不启用硬件 I2C，不冲突 |
| PB8/PB9 | I2C1 重映射 / TIM4 | 本程序软件 I2C 用，不冲突 |
| PA13/PA14 | SWDIO/SWCLK | 留给 ST-Link，不要占用 |
| PC13 | 板载 LED | 只做心跳，不冲突 |

## 3. 温度换算

默认按常见 NTC 参数：

```c
#define NTC_R0_OHM     10000.0f   /* 25℃ 时阻值 */
#define NTC_B_VALUE    3950.0f    /* B 值 */
#define NTC_T0_KELVIN  298.15f
#define SERIES_R_OHM   10000.0f   /* 模块 R1 */
#define TEMP_OFFSET_C  0.0f       /* 校准偏移 */
```

公式：

```
R_ntc = 10K * V_AO / (3.3 - V_AO)
1/T   = 1/298.15 + ln(R_ntc / 10K) / 3950
T(℃)  = 1/T - 273.15 + TEMP_OFFSET_C
```

如果测出来和真实温度差几度：
1. 先看 OLED 上的 `V`、`ADC`、`R` 是否合理（常温 V≈1.65V、R≈10K）；
2. 用体温/冰水等已知温度算一下实际 R，再选更接近的 `NTC_B_VALUE` 或加 `TEMP_OFFSET_C`；
3. 不同模块的 NTC 可能是 B=3435/3950，改 `NTC_B_VALUE` 即可。

## 4. 编译与烧录

前置：STM32CubeCLT（`cmake`、`ninja`、`arm-none-eabi-gcc`、`STM32_Programmer_CLI`）已在 PATH。

> `CMakeLists.txt` 顶部的 `FW_PACK` 默认指向本机的 STM32CubeF1 HAL 包（我使用的路径是`E:/stm32/Repository/STM32Cube_FW_F1_V1.8.0`），
> 换机器时请修改这一行，或配置时传 `-DFW_PACK=你的路径`。

```powershell
cd stm32-sensor
.\build.ps1      # 生成 build\stm32_sensor.elf / .bin / .hex
.\flash.ps1      # 用 ST-Link 烧录并复位
```

产物：`build/stm32_sensor.elf`、`stm32_sensor.bin`、`stm32_sensor.hex`。

## 5. 串口协议

STM32 每 1 秒从 USART1 输出一行（`\r\n` 结尾）：

```json
{"device":"stm32-real-01","temp_mc":25310,"humi_mc":0}
```

- `temp_mc`：**毫摄氏度**整数（25310 = 25.310℃）；用整数是为了不在 MCU 上格式化浮点；
- `humi_mc`：热敏模块没有湿度，固定 0；网关协议要求 `humi` 字段，桥接脚本会发 `0.0`；
- 传感器读数无效（没接/短路/开路）时**不发送**这一行，OLED 显示 `TEMP ERROR`。

## 6. PC 端桥接（Windows）

```bash
pip install pyserial paho-mqtt
cd stm32-sensor\bridge
python bridge_mqtt.py --port COM3 --broker 127.0.0.1 --mqtt-port 1883
```

桥接脚本做的事：

```
COM3 读一行 -> 解析 {"temp_mc":...} -> 换算成 {"device":"stm32-real-01","temp":25.31,"humi":0.0,"ts":...}
 -> MQTT publish sensor/stm32-real-01/data
```

不接硬件时可以先测桥接和 MQTT 链路：

```powershell
echo '{"device":"stm32-real-01","temp_mc":25310,"humi_mc":0}' | python bridge_mqtt.py --stdin
```

## 7. 联调步骤

1. 先只接 ST-Link，烧录并确认 `flash.ps1` 输出 `Download verified successfully`；
2. 接 USB-TTL（PA9→RXD、PA10→TXD、GND→GND），打开桥接脚本：
   - 如果终端没有任何输出：检查 COM 口号、RXD/TXD 是否交叉、GND 是否共地、波特率 115200；
   - 如果输出 `[跳过] 不是 JSON`：说明有数据但内容不对，确认烧录的是本固件、波特率 115200；
3. 确认 OLED 显示：`STM32 TEMP SENSOR` / `TEMP 25.xx C` / `ADC ...` / `V ...` / `R ...`；
4. 启动 WSL 里的 broker、服务器、QEMU 网关，再启动桥接：
   ```bash
   # WSL
   mosquitto -c /tmp/mosq.conf -d
   cd ~/server && ./run.sh
   bash edge-gateway/scripts/host/run-demo.sh
   # Windows
   python stm32-sensor\bridge\bridge_mqtt.py --port COM3
   ```
5. 验证：
   ```bash
   curl -s http://127.0.0.1:8000/api/devices   # 应出现 stm32-real-01
   ```
   或浏览器打开 `http://localhost:8000/`、Qt 上位机下拉框应出现 `stm32-real-01`；
6. 用手捂住热敏电阻（或靠近热源）看数值上升，OLED 和服务器都应变化；
7. 注意：模拟器里如果也有 `stm32-01` 之类的设备，和真实设备使用不同名字
   （本固件是 `stm32-real-01`），不要和模拟器重名。

## 8. 调试信息

- `dbg_adc_raw` / `dbg_temp_mc` / `dbg_valid` 是全局变量，可用 ST-Link 的 Live Watch 查看；
- PC13 LED 每秒翻转一次：不闪 = 卡死或没供电；
- OLED 不亮：先量 PB6（应为 0V）和 PB7（应为 3.3V）；若屏幕改接 3.3V/GND，
  再量模块 VCC/GND；
- 串口没数据：先确认桥接脚本和 USB-TTL 的 RXD/TXD 是否接反，再看 PA9 是否有波形。

## 9. 工程结构

```
stm32-sensor/
├── CMakeLists.txt          # HAL 源文件列表、编译/链接参数
├── build.ps1 / flash.ps1   # 编译 / 烧录
├── cmake/arm-none-eabi.cmake
├── Core/
│   ├── Inc/
│   │   ├── oled.h
│   │   └── stm32f1xx_hal_conf.h
│   └── Src/
│       ├── main.c          # ADC 采样、NTC 换算、OLED 显示、UART 上报
│       ├── oled.c          # SSD1306 软件 I2C 驱动（PB8/PB9）
│       ├── startup_stm32f103xb.s
│       └── system_stm32f1xx.c
├── ld/STM32F103XB_FLASH.ld
└── bridge/bridge_mqtt.py   # PC 端串口 -> MQTT 桥接
```

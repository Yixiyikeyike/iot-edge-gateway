# 板级移植：vexpress-a9 → vexpress-a15

> 日期：2026-12-19
> 目标：让同一个网关程序、同一份 rootfs 在 QEMU 的 `vexpress-a15` 机器上跑通；
> 只改设备树、CPU 和 QEMU 启动参数，应用层代码零修改。

## 一、结论

| 项目 | vexpress-a9（原平台） | vexpress-a15（新平台） |
|---|---|---|
| QEMU 机器 | `-M vexpress-a9` | `-M vexpress-a15` |
| CPU | `cortex-a9`（默认） | `-cpu cortex-a15` |
| 设备树 | `vexpress-v2p-ca9.dtb` | `vexpress-v2p-ca15-tc1.dtb` |
| 内存 | 实际 `-m 512M`（DTB 声明 1GB） | 实际 `-m 1024M`（DTB 声明 1GB） |
| CPU 核数 | 实际 `-smp 1`（DTB 4 个 CPU 节点） | 实际 `-smp 2`（DTB 2 个 CPU 节点） |
| 内核 | zImage 6.18.7（复用） | 同一个 zImage |
| 根文件系统 | rootfs.ext2 64M（复用） | 同一个 rootfs.ext2 |
| 网关程序 | 未修改 | 未修改 |

验证结果：

- 内核启动日志：`OF: fdt: Machine model: V2P-CA15`
- `smp: Brought up 1 node, 2 CPUs`
- `/proc/cpuinfo`：`CPU part : 0xc0f`（Cortex-A15）×2
- `Hardware : ARM-Versatile Express`
- 网卡：`smsc911x ... eth0: SMSC911x/921x identified`
- 根文件系统：`EXT4-fs (mmcblk0): mounted filesystem ...`
- 网关自动启动：MQTT 连接 `tcp://10.0.2.2:1883`，状态服务 `:8080`
- 服务器能看到 `local-sim` + 3 个 `sensor_sim` 设备，告警正常产生
- HTTP 下发舵机 45° 后，网关回执 `result=ok`，状态 `servo=45`
- 应用层（网关/服务器/上位机）源码没有改动

## 二、需要准备的东西

1. **QEMU**：支持 `vexpress-a15` 和 `cortex-a15`。本机 QEMU 10.2.1 已支持。
2. **ca15 设备树**：`vexpress-v2p-ca15-tc1.dtb`。
   - 本机内核构建目录已有：
     ```
     ~/buildroot-lab/vexpress-a9/build/linux-6.18.7/arch/arm/boot/dts/arm/vexpress-v2p-ca15-tc1.dtb
     ```
   - 若不存在，在相同目录执行：
     ```bash
     make ARCH=arm CROSS_COMPILE=~/buildroot-lab/vexpress-a9/host/bin/arm-buildroot-linux-gnueabihf- \
          vexpress-v2p-ca15-tc1.dtb
     ```
3. **zImage / rootfs.ext2**：直接复用 a9 的产物（应用和用户态是 ARMv7，通用）。
4. **一组 a15 镜像目录**（建议单独放，避免和 a9 混在一起）：
   ```
   ~/buildroot-lab/vexpress-a15/images/
   ├── zImage
   ├── rootfs.ext2
   ├── vexpress-v2p-ca15-tc1.dtb
   └── start-qemu-a15.sh
   ```
   本次直接从 `~/buildroot-lab/vexpress-a9/images/` 与内核构建目录复制；
   也可以执行 `bash edge-gateway/scripts/host/prepare-a15-images.sh` 自动完成复制并生成启动脚本。

> 说明：QEMU 镜像里没有单独的“vexpress-a15 镜像文件”，QEMU 用 `-M vexpress-a15`
> 模拟主板，再用 `-dtb` 描述这块板的 CPU/内存/外设；所以关键是 DTB。

## 三、启动命令

```bash
qemu-system-arm \
  -M vexpress-a15 -cpu cortex-a15 -smp 2 -m 1024M \
  -kernel zImage -dtb vexpress-v2p-ca15-tc1.dtb \
  -drive file=rootfs.ext2,if=sd,format=raw \
  -append "console=ttyAMA0,115200 rootwait root=/dev/mmcblk0 rw" \
  -net nic,model=lan9118 -net user \
  -nographic -no-reboot
```

或者直接运行项目脚本（会自动启动 3 个模拟设备）：

```bash
bash edge-gateway/scripts/host/run-demo-a15.sh
```

> 说明：a15 的 DTB 里有两个 CPU 节点。用 `-smp 1` 启动时内核会打印
> `GIC CPU mask not found - kernel will fail to boot.`（实际仍能启动，但日志不干净）；
> 改成 `-smp 2` 后两核正常启动，上面的警告消失。

## 四、验证过程

### 1. 启动与 CPU/设备树

```bash
cat /proc/device-tree/model       # V2P-CA15
grep -m2 "CPU part" /proc/cpuinfo # CPU part : 0xc0f（Cortex-A15）
grep -m1 Hardware /proc/cpuinfo   # ARM-Versatile Express
uname -a                          # Linux buildroot 6.18.7 ... armv7l
```

### 2. 外设

- 网卡：`eth0`（SMSC911x），通过 QEMU user-mode 网络访问 `10.0.2.2:1883`
- 存储：`/dev/mmcblk0`（PL181 SD）
- 串口：`ttyAMA0`（PL011）
- GPIO sysfs：`/sys/class/gpio/gpiochip512`、`514`、`522`、`524`（PL061/系统寄存器）

> `gateway.conf` 中执行器目前是 `gpio_mode = 0`（写 `/tmp/actuator_state.json` 模拟），
> 所以不需要改 GPIO 编号；如果切到 `gpio_mode = 1`，需要按 `/sys/class/gpio` 的 chip 基址重新确认。

### 3. 网关与全链路

启动 a15 镜像后：

- QEMU 串口自动登录并启动 3 个模拟设备
- 服务器 `/api/devices` 看到 4 个设备（`local-sim`、`stm32-01`、`stm32-02`、`esp32-03`）
- `stm32-02`（45℃）触发 `temp_high` 告警，可在 `/api/alarms?device=stm32-02` 查到
- `POST /api/control {"device":"servo","value":45}` 后：
  - 服务器 `last_ack.result = ok`
  - 网关状态服务 `actuators.servo = 45`

## 五、设备树差异（用于后续练习）

对比 `vexpress-v2p-ca9.dtb` 与 `vexpress-v2p-ca15-tc1.dtb`：

| 节点/属性 | ca9 | ca15 |
|---|---|---|
| `model` | `V2P-CA9` | `V2P-CA15` |
| CPU `compatible` | `arm,cortex-a9` | `arm,cortex-a15` |
| CPU 节点数 | 4 | 2 |
| memory | 1GB（`0x60000000`，`0x40000000`） | 1GB（`0x80000000`，`0x40000000`） |
| 外设 | PL011/PL061/PL181/LAN9118 等 | 基本同族（QEMU 模拟） |

后续可以做的设备树练习：

1. 用 `dtc -I dtb -O dts` 反编译对比两份 DTS；
2. 在根节点加一个 `gpio-leds` 节点（使用现有 GPIO 控制器）；
3. 用 `dtc -I dts -O dtb` 编译新 DTB，启动并在 `/proc/device-tree`、`/sys/class/leds`、`gpioinfo` 验证。

## 六、可复现的后续改进

当前 ca15 的 DTB 是从内核构建目录手动复制到独立的 a15 images 目录的，a9 的 Buildroot 配置没有改。
如果希望 Buildroot 一次构建同时输出两份 DTB，可把 `.config` 中的

```
BR2_LINUX_KERNEL_INTREE_DTS_NAME="arm/vexpress-v2p-ca9"
```

改为

```
BR2_LINUX_KERNEL_INTREE_DTS_NAME="arm/vexpress-v2p-ca9 arm/vexpress-v2p-ca15-tc1"
```

然后重新构建内核/镜像，`output/images/` 会同时出现两个 DTB。

## 七、已知说明

- a15 验证使用 3 个 `sensor_sim` + 本地 `local-sim`（共 4 个设备）。
- 真实 STM32 节点通过 PC 串口桥接接入 MQTT，与网关运行在哪块板上无关，已在 a9 环境验证；
  本次 a15 验证使用模拟设备。
- 网关源码、服务器源码、Qt 源码均未修改。

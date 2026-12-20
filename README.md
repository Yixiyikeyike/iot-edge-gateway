# 物联网边缘网关系统

基于 ARM Linux 的边缘网关 + MQTT/HTTP 服务器 + Qt 上位机 + 真实 STM32 温度检测节点的完整物联网闭环系统。

- **边缘网关**（C，ARM Linux）：采集多台 MQTT 传感器设备的数据，本地 SQLite 存储、告警判断、执行器控制，并把数据转发给服务器
- **服务器**（Python）：MQTT → HTTP 协议转换，维护多设备实时状态、历史数据和告警，向上位机提供 REST 接口
- **Qt 上位机**（Qt 6 / C++）：多设备下拉切换、实时数据表、历史曲线、告警规则、CSV 导出、执行器控制
- **真实 STM32 节点**（HAL C）：热敏电阻 ADC 采集 + OLED 显示 + 串口 JSON 输出，经 PC 桥接接入 MQTT

![Qt 上位机界面](docs/screenshots/real-stm32-node.png)

## 一、系统架构

```
                         ┌──────────────────────────────┐
                         │        Windows 11            │
                         │  ┌────────────────────────┐  │
                         │  │ Qt 上位机 (C++/Qt 6)   │  │
                         │  └───────────┬────────────┘  │
                         │              │ HTTP :8000    │
                         │  ┌───────────▼────────────┐  │
                         │  │ PC 桥接脚本 (Python)    │  │
                         │  └───────────┬────────────┘  │
                         │              │ MQTT          │
                         └──────────────┼───────────────┘
                                        │
                         ┌──────────────▼───────────────┐
                         │    WSL (Ubuntu)              │
                         │  ┌────────────┐  ┌────────┐  │
                         │  │ mosquitto  │  │ 服务器  │  │
                         │  │  :1883     │◄─┤  :8000 │  │
                         │  └─────┬──────┘  └────────┘  │
                         └────────┼─────────────────────┘
                                  │ MQTT
                 ┌────────────────┼─────────────────┐
                 │                │                 │
        ┌────────▼─────────┐  ┌───▼──────────────┐  │
        │ QEMU vexpress-a9 │  │ 真实 STM32F103   │  │
        │ ARM Linux 网关    │  │ 热敏电阻 + OLED  │  │
        │ 采集/存储/告警    │  │ UART 1Hz 上报    │  │
        │ 转发/控制         │  └──────────────────┘  │
        └──────────────────┘                         │
           ▲   ▲   ▲                                 │
           │   │   └── 模拟设备 sensor_sim（可多个）   │
           │   └────── 其他 MQTT 传感器（sensor/+/data）│
           └────────── 控制指令回执/告警（gw/ack、gw/alarm）
```

分工：

| 组件 | 位置 | 职责 |
|---|---|---|
| 边缘网关 | QEMU ARM Linux（或任意 ARM Linux 开发板） | 订阅 `sensor/+/data` → 设备注册表、本地 SQLite、告警判断、转发 `gw/telemetry`；订阅 `cmd/actuator` 执行器控制；通过 `gw/ack` 返回执行结果 |
| 服务器 | WSL（Python） | 订阅 `gw/telemetry`、`gw/alarm`、`gw/ack`，维护每台设备状态；提供 HTTP API；下发控制指令 |
| Qt 上位机 | Windows | 轮询服务器、多设备展示、曲线、规则、控制 |
| STM32 节点 | 真实硬件 | 采集温度并通过串口输出 JSON；PC 桥接脚本转为 MQTT 上报 |
| 模拟设备 | QEMU/宿主 | `sensor_sim` 可模拟多台传感器设备，用于开发与压测 |

## 二、功能特性

**边缘网关**

- 多线程模型：主线程 + 5 个模块线程（存储/采集/告警/状态服务/MQTT）+ 状态服务 2 个固定 worker 线程（epoll + 线程池）
- 设备注册表：最多 256 个 MQTT 设备（`GW_MAX_DEVICES`），每台设备独立保存最新温湿度、在线状态、告警冷却时间
- 每设备阈值覆盖：配置 `device.<设备名>.temp_max / humi_max`
- 采集队列：256 槽环形缓冲区（互斥锁 + 条件变量），满时丢弃最旧数据
- 存储：SQLite WAL + 预处理语句 + 每 10 条批量提交；24 小时 / 5000 条滚动窗口；`(device, ts)` 复合索引
- 告警：温度/湿度越限触发，按设备独立冷却（默认 30 秒），通过 `gw/alarm` 上报并驱动蜂鸣器
- 配置热加载：`SIGHUP` 重新解析配置并原子替换（已打开资源如数据库路径需重启）
- 内置状态服务（TCP 8080，HTTP 返回 JSON）：epoll Reactor + 2 个固定 worker 线程；非阻塞读写、连接状态机、generation 防结果错投、有界任务/结果队列、30 秒空闲回收，最多 64 个并发连接
- 应用层可移植性：同一网关程序在 QEMU vexpress-a9 / vexpress-a15 上验证，板级差异集中在设备树与配置，应用层零修改
- 执行器模拟/真实 GPIO：`gpio_mode=0` 写 `/tmp/actuator_state.json`；`gpio_mode=1` 通过 sysfs 控制蜂鸣器/舵机/LED

**服务器**

- 纯标准库 HTTP 服务（`ThreadingHTTPServer`）+ paho-mqtt + SQLite
- 多设备状态：设备列表、在线判定（15 秒）、实时/历史/告警/指令/控制接口
- 遥测、告警、指令历史分别滚动保留 5000 / 1000 / 1000 条
- 累计遥测计数 `telemetry_total`，用于端到端到达率统计

**Qt 上位机**

- 顶部设备下拉框 + 选中设备实时数据表（温度、湿度、最后更新、在线/告警状态）
- 每设备独立 120 点曲线缓存；切换设备立即切换曲线
- 高温规则滞回（阈值触发、阈值-1℃ 解除）、按设备独立判断
- 喇叭/舵机控制、查询历史、导出 CSV
- 启动参数 `--device <设备名>`

**STM32 温度节点**

- STM32F103C8T6 + HAL 库；PA2（ADC1_IN2）读取 YL-38 热敏电阻模块 AO
- NTC B 值公式换算温度（默认 10K@25℃、B=3950、模块串联电阻 10K）
- 0.96 寸 SSD1306 OLED（软件 I2C，PB8/PB9）显示温度、ADC、电压、电阻
- USART1（PA9/PA10，115200）每秒输出 JSON：`{"device":"stm32-real-01","temp_mc":20320,"humi_mc":0}`
- PC 桥接脚本读取 COM 口 → MQTT `sensor/stm32-real-01/data`

## 三、目录结构

```
.
├── README.md                 本文档
├── edge-gateway/             C 边缘网关（ARM Linux）
│   ├── src/                  main/config/device/queue/storage/alarm/collector/actuator/mqtt_client/status_srv/log
│   ├── include/gw.h
│   ├── config/gateway.conf
│   ├── deploy/               开机启动脚本与测试脚本
│   ├── scripts/              Buildroot/QEMU 构建与运行脚本（含 a9/a15 启动脚本）
│   ├── tools/                sensor_sim / cmd_sim 模拟器
│   ├── tests/                状态服务并发基准与异常场景测试
│   └── README.md
├── mqtt-http-server/         Python MQTT→HTTP 服务器
│   ├── server/               main/config/state/storage/mqtt_bridge/http_api
│   ├── test/                 fake_gateway / stress_devices 测试工具
│   ├── scripts/              启动/压测脚本
│   ├── deploy/mosquitto-lan.conf
│   └── README.md
├── qt-upper/                 Qt 6 上位机
│   ├── src/                  mainwindow/apiclient/curvewidget/main
│   ├── build.bat
│   └── README.md
├── stm32-sensor/             STM32 HAL 温度节点
│   ├── Core/                 main.c / oled.c / HAL 配置
│   ├── bridge/bridge_mqtt.py 串口→MQTT 桥接
│   ├── build.ps1 / flash.ps1
│   └── README.md
└── docs/
    ├── multi-device.md       多设备支持设计说明
    ├── stress-test.md        压力测试报告
    ├── status-service-epoll.md  状态服务 epoll + 线程池改造与并发测试
    ├── board-porting.md      vexpress-a9 → a15 板级移植验证
    └── screenshots/          界面截图
```

各组件详细说明见对应目录的 `README.md`。

## 四、通信协议

### MQTT 主题

| 主题 | 方向 | QoS | 说明 |
|---|---|---|---|
| `sensor/<device>/data` | 传感器 → 网关 | 0/1 | 上行遥测：`{"device":"stm32-01","temp":25.3,"humi":60.1,"ts":...}` |
| `gw/telemetry` | 网关 → 服务器 | 0 | 网关转发（含设备名）：`{"device","temp","humi","ts","gw_ts","source"}` |
| `gw/alarm` | 网关 → 服务器 | 1 | 告警：`{"type":"temp_high","device":"stm32-01","value":45.1,"limit":35,"ts":...}` |
| `gw/ack` | 网关 → 服务器 | 1 | 执行器回执：`{"device":"servo","value":45,"result":"ok","ts":...}` |
| `cmd/actuator` | 服务器 → 网关 | 1 | 控制指令：`{"device":"buzzer","value":1}`，`device` 为 `buzzer`/`servo` |

> 执行器（蜂鸣器/舵机）位于网关本体，因此控制指令不带传感器设备名。

### HTTP 接口（服务器 :8000）

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/api/health` | 健康检查 |
| GET | `/api/devices` | 设备列表（在线、实时值、告警状态） |
| GET | `/api/status` | 完整状态：`devices[]` + `actuators` + `gateway` + `stats` |
| GET | `/api/latest?device=<id>` | 单设备实时值（不传取第一个在线设备） |
| GET | `/api/history?device=<id>&limit=60` | 历史遥测（`limit` 最大 500） |
| GET | `/api/alarms?device=<id>&limit=20` | 告警历史 |
| GET | `/api/commands?limit=20` | 指令历史及回执 |
| POST | `/api/control` | 下发 `{"device":"buzzer","value":1}` 或 `{"device":"servo","value":0..180}` |
| GET | `/` | 浏览器测试页（设备表格 + 控制按钮） |

接口字段与示例见 [mqtt-http-server/README.md](mqtt-http-server/README.md)。

## 五、快速开始

### 1. 消息 broker

```bash
# 安装 mosquitto 后（WSL）
mosquitto -c mqtt-http-server/deploy/mosquitto-lan.conf -d
```

要求监听 `0.0.0.0:1883`，允许匿名访问（演示环境）。

### 2. 服务器

```bash
cd mqtt-http-server
pip install -r requirements.txt     # paho-mqtt
./run.sh                            # 默认 HTTP 0.0.0.0:8000，MQTT 127.0.0.1:1883
# 验证：curl http://127.0.0.1:8000/api/health
```

配置文件为 `mqtt-http-server/config.json`。

### 3. 边缘网关

网关是 ARM Linux 二进制，支持在 QEMU `vexpress-a9`（Buildroot）中运行；构建与部署步骤见 [edge-gateway/README.md](edge-gateway/README.md)。

核心流程：

1. 用 Buildroot 生成 ARM 根文件系统（包含 `sqlite3`、`paho-mqtt-c`、`cjson`）；
2. 将 `edge-gateway` 交叉编译后放入 rootfs overlay（脚本见 `edge-gateway/scripts/`）；
3. QEMU 启动镜像后网关开机自启，默认 `broker_uri = tcp://10.0.2.2:1883`。

> 在真实 ARM Linux 开发板上运行时，把 `config/gateway.conf` 的 `broker_uri` 改成实际 broker 地址，并确保依赖库存在。
>
> 演示脚本：`edge-gateway/scripts/host/run-demo.sh`（a9，状态服务 8080 映射到宿主 18080）、
> `run-demo-a15.sh`（a15，板级移植验证）。

### 4. 模拟设备（可选）

QEMU 内：

```bash
sensor_sim -H 10.0.2.2 -d stm32-01 -i 2 &
sensor_sim -H 10.0.2.2 -d stm32-02 -t 45 -i 2 &
sensor_sim -H 10.0.2.2 -d esp32-03 -t 18 -u 45 -i 2 &
```

`-t` 基准温度、`-u` 基准湿度、`-i` 上报间隔（秒）。每个模拟器使用唯一的 MQTT client_id。

### 5. Qt 上位机

```bat
cd qt-upper
build.bat
build\EdgeGatewayUpper.exe
```

构建依赖 Qt 6 + MinGW + CMake，详见 [qt-upper/README.md](qt-upper/README.md)。

### 6. 真实 STM32 节点

按 [stm32-sensor/README.md](stm32-sensor/README.md) 接线，使用 STM32CubeCLT / CMake 构建并烧录：

```powershell
cd stm32-sensor
.\build.ps1
.\flash.ps1
```

PC 端桥接：

```powershell
pip install pyserial paho-mqtt
python stm32-sensor\bridge\bridge_mqtt.py --port COM3
```

## 六、压力测试结果

测试环境：QEMU `vexpress-a9`（Cortex-A9，512MB，TCG 软件模拟）+ WSL 服务器 + mosquitto，完整报告见 [docs/stress-test.md](docs/stress-test.md)。

| 设备数（每台 1 条/秒） | 总速率 | 服务器到达率 | 网关本地队列丢弃 | 本地落库丢失率 |
|---:|---:|---:|---:|---:|
| 64 | 64 条/秒 | 100% | 0 | 0% |
| 128 | 128 条/秒 | 100% | 0 | 0% |
| 144 | 144 条/秒 | 100% | 45 | 0.52% |
| 160 | 160 条/秒 | 100% | 316 | 3.29% |
| 255 | 255 条/秒 | 100% | 2758 | 18.0% |

1 小时稳定性测试（120 台 × 1 条/秒）：

- 发送 432,000 条，网关/服务器均收到 432,000 条（100%）
- 网关本地队列丢弃 16 条（0.0037%）
- 网关进程 RSS 稳定在约 4.4 MB；服务器 RSS 约 34 MB 不变
- QEMU 单核 CPU 平均约 42%（`ps` 统计）

结论：当前版本支持 256 个设备槽位；以本地落库丢失 ≤2% 为标准，稳定流量约 150 条/秒；演示负载建议 120 条/秒（120 台 × 1 条/秒），保留约 20% 余量。

> 压测的“丢弃”发生在网关本地 SQLite 队列；网关的 MQTT 转发路径独立于该队列，因此服务器到达率在全部档位都是 100%。

### 状态服务并发测试（epoll + 线程池）

每个请求新建 TCP 连接，3 秒压测（详见 [docs/status-service-epoll.md](docs/status-service-epoll.md)）：

| 平台 | 并发客户端 | 错误 | QPS | P99 |
|---|---:|---:|---:|---:|
| vexpress-a9（1 核 / 512MB） | 16 | 0 | 408.5 | 64.87ms |
| vexpress-a9（1 核 / 512MB） | 64 | 0 | 449.8 | 167.68ms |
| vexpress-a15（2 核 / 1GB） | 16 | 0 | 741.5 | 34.30ms |
| vexpress-a15（2 核 / 1GB） | 64 | 0 | 708.0 | 112.44ms |

旧 `select` 单线程实现在 16 并发时出现超时；新实现 64 并发 0 错误，并支持慢客户端隔离、半包/超大请求处理和 30 秒空闲回收。

## 七、真实硬件节点说明

- **STM32**：STM32F103C8T6（ST-Link SWD 烧录，64KB Flash）
- **温度传感器**：YL-38 热敏电阻模块（LM393 + 10K NTC），AO 接 PA2（ADC1_IN2）；模块 VCC 接 3.3V
- **显示**：0.96 寸 SSD1306 I2C OLED（SCL=PB8，SDA=PB9，软件 I2C）
- **串口**：USART1 PA9（TX）→ USB-TTL RXD，PA10（RX）→ USB-TTL TXD，115200 8N1
- **OLED 供电**：固件兼容 PB6（GND）/PB7（VCC）接法；推荐改接 GND/3.3V（原因见 stm32-sensor README）
- **PC 桥接**：CH340（如 COM3）→ Python 脚本 → MQTT

## 八、设计要点

### 网关线程与队列

- 主线程：启动资源、处理 `SIGHUP`/`SIGTERM`、打印状态；
- MQTT 回调线程：解析 JSON → 设备注册表 → 入队 → 转发；
- 存储线程：队列 → SQLite（批量事务）；
- 告警线程：遍历设备，判断阈值与冷却；
- 状态服务：epoll Reactor 线程 + 2 个固定 worker 线程（线程池），详见下文。

采集队列为 256 槽定长环形缓冲区（`head/tail/count` + 互斥锁 + 条件变量），满时丢弃最旧数据，保证生产者（网络线程）不阻塞。

### 状态服务：epoll + 线程池

- Reactor 独占 socket：非阻塞 `accept4/read/send/close`，处理半包、部分发送（`EPOLLOUT`）和 30 秒空闲回收；
- 2 个 worker 只负责调用 `status_build_json()` 生成响应，通过有界任务队列（128）/结果队列（256）和 `eventfd` 与 Reactor 通信；
- 连接带 generation 编号，避免连接关闭、槽位复用后旧结果错发；
- 最多 64 个并发连接；任务队列满时关闭连接，结果队列满时丢弃并计数；
- 单客户端/低并发下比原来的 `select` 多一次线程切换开销，收益主要体现在多客户端并发（见压测对比）。

### 存储

- SQLite WAL；每 10 条 commit；24h / 5000 条滚动清理；
- `(device, ts)` 复合索引，支持按设备查询历史；
- 数据库连接由存储线程独占，避免跨线程锁竞争。

### 设备维度

- 设备第一次上报时自动注册；最多 256 个槽位；
- 在线判定：`now - last_seen <= device_timeout_seconds`（默认 15 秒）；
- 告警冷却按设备独立，避免多设备同时告警时互相抑制。

## 九、已知限制

- 单网关部署：服务器当前只汇聚一个网关；多网关需要主题/报文增加 gateway 维度；
- 无 TLS/认证：演示环境使用匿名 MQTT，无账号体系；
- 无断点续传：网关断网期间的数据只落本地，不会自动补传；
- 控制执行器属于网关本体（蜂鸣器/舵机），不支持按传感器设备分地址控制；
- 真实温度节点只有温度，没有湿度：协议要求 `humi` 字段，桥接固定发送 `0.0`；
- 状态服务是调试/监控接口：只处理完整请求头并返回状态 JSON，不是完整 HTTP 服务；worker 线程暂未纳入心跳监控；
- 压测数据来自 QEMU TCG 软件模拟，不能直接等同于真实 ARM 板性能。

## 十、文档索引

- [edge-gateway/README.md](edge-gateway/README.md) — 网关架构、配置、编译、运行、测试
- [mqtt-http-server/README.md](mqtt-http-server/README.md) — 服务器协议、HTTP 接口、部署
- [qt-upper/README.md](qt-upper/README.md) — 上位机界面、构建、设计
- [stm32-sensor/README.md](stm32-sensor/README.md) — STM32 接线、固件、桥接
- [docs/multi-device.md](docs/multi-device.md) — 多设备支持设计
- [docs/stress-test.md](docs/stress-test.md) — 压测方法与结果
- [docs/status-service-epoll.md](docs/status-service-epoll.md) — 状态服务 epoll + 线程池改造与并发测试
- [docs/board-porting.md](docs/board-porting.md) — vexpress-a9 → a15 板级移植验证

---

## 十一、License

本项目原创代码采用 [MIT License](LICENSE)。第三方组件、STM32CubeF1 文件版权及完整依赖许可证说明见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。

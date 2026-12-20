# 边缘网关（Edge Gateway）—— 基于 ARM Linux 的物联网网关进程

> **支持任意多个远端 MQTT 设备**：每个设备独立维护最新值、在线状态、告警冷却与阈值。
> 多设备设计细节见 [../docs/multi-device.md](../docs/multi-device.md)。

> 运行平台：QEMU 模拟的 ARM vexpress-a9 开发板（并验证 vexpress-a15），Buildroot 构建的嵌入式 Linux（内核 6.18.7）
> 开发语言：C（C11）+ POSIX 线程 + SQLite3 + paho.mqtt.c + cJSON
>
> 板级移植见 [../docs/board-porting.md](../docs/board-porting.md)，状态服务并发设计见 [../docs/status-service-epoll.md](../docs/status-service-epoll.md)。

---

## 一、项目是做什么的

这是一个跑在 ARM 开发板上的**边缘网关进程**，它在整个物联网系统中的位置是"数据中转 + 本地决策"：

```
       上行采集                                    下行控制
┌──────────────┐                            ┌──────────────┐
│ STM32 / ESP32│──┐                      ┌──│  Qt 上位机    │
│  温湿度传感器 │  │                      │  │  （PC）       │
└──────────────┘  │   MQTT               │  └──────────────┘
                  ▼                      ▲          │
           ┌─────────────┐               │          │ MQTT
           │ MQTT Broker │               │          ▼
           │ (mosquitto) │               │   ┌─────────────┐
           └─────────────┘               │   │ MQTT Broker │
                  │                      │   └─────────────┘
                  │ 订阅 sensor/+/data    │          │ 订阅 cmd/actuator
                  ▼                      │          ▼
        ╔═══════════════════════════════════════════════════╗
        ║              ★ 本项目：边缘网关进程 ★              ║
        ║                                                   ║
        ║   MQTT 订阅 ──► JSON 解析 ──► 采集队列 ──► SQLite  ║
        ║        │                          │                ║
        ║        │                          ▼                ║
        ║        │                    阈值判断 ──► GPIO 蜂鸣器║
        ║        ▼                          │                ║
        ║   转发 gw/telemetry ──────────────┴──► gw/alarm    ║
        ║                                                   ║
        ║   指令解析 ──► GPIO 输出（蜂鸣器/舵机/状态灯）      ║
        ╚═══════════════════════════════════════════════════╝
                  │                          ▲
                  │ 发布 gw/telemetry         │ 发布 cmd/actuator
                  ▼                          │
           ┌─────────────┐            ┌─────────────┐
           │  Win11 服务器 │            │  Qt 上位机   │
           │ （Qt 显示）   │            └─────────────┘
           └─────────────┘
```

**网关负责四件事**：

| 功能 | 说明 |
|---|---|
| **采集** | 订阅设备上报的温湿度（MQTT），同时支持本地传感器采集（本项目中用"读文件"模拟串口传感器） |
| **存储** | 数据写入 SQLite，采用**滚动窗口**策略（按时间 + 按条数双限制），保证数据库体积有上界 |
| **转发** | 把数据重新发布到 `gw/telemetry`，供服务器/Qt 显示 |
| **告警** | 温度/湿度超阈值时，本地蜂鸣器响 + 发布 `gw/alarm`，并带冷却时间防止刷屏 |
| **下行控制** | 订阅 `cmd/actuator`，解析 JSON 指令，操作 GPIO（蜂鸣器/舵机/状态灯），并回执 `gw/ack` |
| **可观测性** | 自带 TCP 状态服务（HTTP 返回 JSON），可查看行数/队列/心跳/执行器状态 |
| **配置热加载** | `kill -HUP` 重新读配置，阈值和采集周期立即生效 |
| **线程看门狗** | 各线程定期打心跳，超时未更新则记录告警日志 |

---

## 二、技术栈对照

| 技术点 | 在本项目中的落点 | 文件 |
|---|---|---|
| 文件 I/O | 日志文件追加写、模拟传感器输入文件读取、GPIO sysfs 读写 | `log.c` `collector.c` `actuator.c` |
| 串口编程 | `collector.c` 预留了读取串口数据的接口（用读文件模拟，换成 `termios` + `read` 即可） | `collector.c` |
| 多线程 pthread | 5 个模块线程（存储/采集/告警/状态服务/MQTT）+ 状态服务 2 个固定 worker 线程 | 各模块、`status_srv.c` |
| 线程同步 | 环形队列 + 互斥锁 + 条件变量（生产者-消费者）；任务/结果队列 + eventfd | `queue.c`、`status_srv.c` |
| 进程/信号处理 | `SIGINT`/`SIGTERM` 优雅退出、`SIGHUP` 热加载、忽略 `SIGPIPE` | `main.c` |
| 时间函数 | `clock_gettime` 毫秒级日志时间戳、`time()` 数据时间戳、冷却计时 | `log.c` `alarm.c` |
| 内存管理 | 动态分配 JSON 后统一释放、结构体值传递避免悬垂指针 | `mqtt_client.c` |
| 文件系统操作 | 递归创建目录（mkdir -p）、文件权限、WAL 日志文件 | `storage.c` |
| Socket 编程 | 手写 TCP 服务：epoll + 非阻塞 socket + 固定线程池（Reactor + worker）、eventfd、`MSG_NOSIGNAL` | `status_srv.c` |
| MQTT 协议 | 订阅/发布、QoS 0/1、遗嘱会话（cleansession=0）、断线重连 | `mqtt_client.c` |
| paho.mqtt.c | 同步 API + 回调模型，注意回调线程里不能 `waitForCompletion` | `mqtt_client.c` |
| JSON 解析 | cJSON 解析/组装消息，字段校验与容错 | 多处 |
| TCP/IP 基础 | 套接字编程、字节序转换（htons/htonl）、地址复用 | `status_srv.c` |
| SQLite3 | 建表、索引、预处理语句、WAL 模式、批量事务 | `storage.c` |
| SQL 语句 | INSERT / SELECT COUNT / DELETE ... WHERE / 子查询 LIMIT | `storage.c` |
| 滚动窗口策略 | 按时间删除 + 按条数删除，双保险控制数据库大小 | `storage.c` |

---

## 三、目录结构

```
edge-gateway/
├── README.md                本文档
├── Makefile                 交叉编译脚本
├── include/
│   └── gw.h                 公共头文件：配置结构、队列接口、各模块声明
├── src/
│   ├── main.c               主线程：初始化、信号处理、生命周期管理
│   ├── config.c             配置文件解析 + 热加载
│   ├── log.c                分级日志（带毫秒时间戳）+ 心跳实现
│   ├── device.c             设备注册表（每设备最新值/在线/告警冷却）
│   ├── queue.c              采集数据环形队列
│   ├── storage.c            SQLite 存储（批量事务 + 滚动窗口）
│   ├── collector.c          本地采集线程（模拟串口传感器）
│   ├── alarm.c              阈值告警 + 线程看门狗
│   ├── actuator.c           GPIO 执行器（sysfs / 模拟两种模式）
│   ├── mqtt_client.c        MQTT 连接、订阅、JSON 分发
│   └── status_srv.c         TCP 状态服务（epoll + 线程池，HTTP JSON）
├── tools/
│   ├── sensor_sim.c         模拟 STM32/ESP32 上报温湿度
│   └── cmd_sim.c            模拟 Qt 上位机下发控制指令
├── config/
│   └── gateway.conf         配置文件（带中文注释）
├── deploy/
│   ├── S99gateway           开机自启脚本（busybox init）
│   └── gw_test.sh           端到端自动测试脚本（在开发板内运行）
├── tests/
│   ├── bench_status.py      状态服务并发基准
│   └── test_status_epoll.py 慢客户端/超大请求/断连测试
└── scripts/                 宿主机侧辅助脚本
    ├── README.md            每个脚本的作用与执行顺序
    ├── host/                日常开发：编译 / 部署 / 测试
    │   ├── build.sh
    │   ├── deploy.sh
    │   ├── run-e2e-test.sh
    │   └── verify-runtime.sh
    └── platform/            从零搭环境：Buildroot + QEMU（换机器时重跑）
        ├── 01-setup-defconfig.sh
        ├── 02-start-build.sh
        ├── 03-skip-host-qemu.sh
        ├── 04-add-kernel-config.sh
        ├── 05-add-gateway-packages.sh
        ├── linux-lab.fragment
        ├── 99-build-progress.sh
        ├── boot-and-check.sh
        ├── gpio-sysfs-test.sh
        └── ref-*.sh         参考资料：查包/查内核配置
```

---

## 四、编译与部署

### 1. 准备工具链

使用 Buildroot 生成的交叉工具链：

```bash
export PATH=~/buildroot-lab/vexpress-a9/host/bin:$PATH
```

### 2. 编译

```bash
cd ~/gateway
make CROSS=arm-buildroot-linux-gnueabihf-
```

产物在 `build/`：`gateway`（网关主程序）、`sensor_sim`、`cmd_sim`。

> 也可以在 x86 上直接调试：`make CROSS=`（链接本机的 sqlite3/paho/cjson 开发包）。

### 3. 部署到开发板

项目通过 Buildroot 的 **rootfs overlay** 机制打包进镜像：

```bash
# 把编译产物和配置放进 overlay 目录
mkdir -p ~/gateway/overlay/usr/bin ~/gateway/overlay/etc/init.d
cp build/* ~/gateway/overlay/usr/bin/
cp config/gateway.conf ~/gateway/overlay/etc/
cp deploy/S99gateway ~/gateway/overlay/etc/init.d/
chmod 755 ~/gateway/overlay/usr/bin/* ~/gateway/overlay/etc/init.d/S99gateway

# 告诉 Buildroot 使用这个 overlay
# 在 ~/buildroot-lab/vexpress-a9/.config 里设置：
#   BR2_ROOTFS_OVERLAY="/home/dev/gateway/overlay"

# 重新生成镜像
cd ~/buildroot-lab/buildroot-2026.08.2
make O=~/buildroot-lab/vexpress-a9 -j8
```

### 4. 启动虚拟机

```bash
cd ~/buildroot-lab/vexpress-a9/images
./start-qemu.sh --serial-only
# 登录：root（无密码）
```

网关会由 `/etc/init.d/S99gateway` 开机自启，日志在 `/var/log/gateway.log`。

---

## 五、运行与测试

### 自动测试（推荐）

```sh
# 虚拟机内执行，约 60 秒完成全流程
/usr/bin/gw_test.sh
cat /tmp/test.log
```

测试覆盖：启动 broker → 启动网关 → 模拟上报 → 状态服务 → 数据库 → 下发指令 → 高温告警 → 配置热加载。

### 手动验证

```sh
# 1) 启动 MQTT broker
cat > /tmp/mosq.conf <<EOF
listener 1883 0.0.0.0
allow_anonymous true
EOF
mosquitto -c /tmp/mosq.conf -d

# 2) 启动网关
/etc/init.d/S99gateway start

# 3) 模拟设备上报（每 2 秒一次）
sensor_sim -i 2 &

# 4) 查看状态（另一个终端）
wget -qO- http://127.0.0.1:8080/

# 5) 查数据库
sqlite3 /data/gateway.db "SELECT * FROM telemetry ORDER BY id DESC LIMIT 5;"

# 6) 下发控制指令
cmd_sim -d buzzer -v 1
cmd_sim -d servo  -v 90
cat /tmp/actuator_state.json      # 模拟模式下查看执行器状态

# 7) 制造高温触发告警
sensor_sim -t 45 &
mosquitto_sub -t gw/alarm -C 1

# 8) 热加载配置
vi /etc/gateway.conf              # 改 temp_max
kill -HUP $(cat /var/run/gateway.pid)
tail -5 /var/log/gateway.log

# 9) 停止
/etc/init.d/S99gateway stop
```

### 输入/输出模拟说明

| 模拟对象 | 怎么模拟 | 怎么观察 |
|---|---|---|
| STM32/ESP32 上报 | `sensor_sim` 往 `sensor/<设备>/data` 发 JSON | 网关日志、数据库、状态服务 |
| 本地串口传感器 | 往 `/tmp/sensor_in.txt` 写一行 `温度,湿度` | 采集线程下一轮读取 |
| Qt 上位机下发 | `cmd_sim -d buzzer -v 1` | `/tmp/actuator_state.json`、`gw/ack` |
| 真实 GPIO | 配置 `gpio_mode = 1` | `/sys/class/gpio/gpioN/value` |

---

## 六、关键设计说明

### 1. 为什么用"环形队列 + 条件变量"而不是直接写数据库？

MQTT 回调线程和采集线程是**生产者**，数据库是**消费者**。如果生产者在回调里直接写 SQLite：
- 写入是磁盘 I/O，慢的时候会阻塞回调线程，导致 MQTT 消息堆积甚至断连；
- SQLite 连接被多线程共享还要自己加锁，容易死锁。

用队列解耦后：
- 生产者只做内存拷贝，**毫秒级返回**；
- 消费者按自己的节奏批量落盘；
- 队列满时**丢弃最旧数据**而不是阻塞生产者——网关宁可丢一条旧数据，也不能让整条链路卡住。

### 2. 为什么数据库连接只给存储线程用？

SQLite 默认线程模式下，同一个连接被多线程并发访问需要外部加锁。最省心的做法是**一个线程独占一个连接**（`storage.c` 里所有 SQL 都只在存储线程执行）。状态服务要读行数时，读的是存储线程维护的缓存变量，而不是去查库。

### 3. 滚动窗口怎么做的？

两条 DELETE，双保险：

```sql
-- 按时间：超过保留时长
DELETE FROM telemetry WHERE ts < strftime('%s','now') - 86400;
-- 按条数：只留最新 N 条
DELETE FROM telemetry WHERE id NOT IN
  (SELECT id FROM telemetry ORDER BY id DESC LIMIT 5000);
```

每 30 秒执行一次（而不是每条数据都删一次），避免频繁写库。

### 4. 批量事务为什么必要？

SQLite 默认每条 INSERT 都独立提交，每次提交都要 fsync，SD 卡上大约只能做到几十条/秒。改成"攒 10 条提交一次"后，写吞吐提升一个数量级，同时掉电最多丢 10 条数据——对温湿度这种周期性数据完全可以接受。

### 5. paho 回调里为什么不能 `waitForCompletion`？（本项目真实踩坑）

`msgarrvd` 回调运行在 paho 自己的网络线程上。如果在回调里发布消息并调用 `MQTTClient_waitForCompletion` 等 PUBACK，而 PUBACK 恰恰要由**同一个线程**读取——等于等自己，直接卡到超时（2 秒）。

**现象**：连续下发两三条指令后，网关就不再响应任何消息（日志停在两条订阅记录之后）。

**解决**：发布只入队不等待，由 paho 库自己负责重传和确认。代码里保留了详细注释。

### 6. 看门狗怎么做的？

每个工作线程每轮循环调用 `hb_mark(id)` 打时间戳；告警线程每 5 秒扫一遍，发现某线程超过 15 秒没更新就打印告警日志。状态服务的 `heartbeat_age` 字段也能直接看到各线程心跳年龄，方便定位卡死。

### 7. 状态服务为什么从 select 改成 epoll + 线程池？

原来的状态服务只有一个线程：`select` 监听、`accept` 后直接生成 JSON、`send`、关闭。客户端一多（或一个客户端只发半个请求），其他连接就只能排队。

现在拆成：

- **Reactor（`status_thread`）**：epoll 监听 listen fd、客户端 fd 和 eventfd，负责 accept/read/write/close；
  非阻塞读写，处理半包和部分发送（`EPOLLOUT`），空闲连接 30 秒回收；
- **worker 线程池（2 个）**：只负责调用 `status_build_json()` 生成 HTTP 响应，通过有界任务/结果队列和 eventfd 与 Reactor 通信。

worker 不直接碰 socket，避免“连接已关闭、fd 被复用后 worker 还去 send”的竞态；每个连接有 generation 编号，旧结果会被丢弃。
详细设计、改造前后的压测数据、a9/a15 并发验证和异常场景测试见
[../docs/status-service-epoll.md](../docs/status-service-epoll.md)。

---

## 七、踩坑记录

| 问题 | 原因 | 解决 |
|---|---|---|
| QEMU 里 i.MX6ULL 镜像起不来 | QEMU 的 `mcimx6ul-evk` 没实现 lcdif/dcp/pxp 等外设，内核驱动 probe 时死等 | 换 vexpress-a9（QEMU 完整支持） |
| `/sys/class/gpio` 不存在 | Linux 6.x 里 `GPIO_SYSFS` 依赖 `CONFIG_EXPERT` | 内核配置片段同时打开 `CONFIG_EXPERT=y` |
| mqtt 发几条后不响应 | 回调里 `waitForCompletion` 自锁 | 发布不等待确认 |
| 初始化脚本报 FAILED | `start-stop-daemon -b` 返回码不可靠 | 用 `/proc/<pid>/comm` 判断进程是否存活 |
| 模拟器输出看不到 | stdout 重定向到文件时是全缓冲 | `setvbuf(stdout, NULL, _IOLBF, 0)` |
| 中文注释被破坏 | 用 PowerShell 的 `Get-Content/Set-Content` 读写 UTF-8 文件，把中文按 GBK 解码后写回 | 改用 UTF-8 安全的编辑方式（或直接在 Linux 下编辑） |

---

## 八、常见问题

**Q：这个网关和直接让设备连服务器有什么区别？**
A：三个价值——① 断网时本地仍能存储和告警（本项目 SQLite + 蜂鸣器）；② 减少上行数据量（可在本地做聚合，当前按需转发）；③ 协议适配（设备侧可能是串口/Modbus，网关统一转成 MQTT JSON）。

**Q：数据丢了怎么办？**
A：分三层说。MQTT 用 QoS1 保证指令/告警送达；SQLite 用 WAL + 批量事务，掉电最多丢一个批次（10 条）；队列满时丢最旧数据，保证新数据优先。

**Q：怎么保证线程安全？**
A：共享数据只有三处：采集队列（互斥锁 + 条件变量）、最新值快照（互斥锁）、配置（读写锁位置用互斥锁保护）。数据库连接单线程独占，执行器状态用互斥锁保护，其余都是线程栈上的局部变量。

**Q：配置热加载怎么实现的？**
A：`SIGHUP` 信号只置标志位（信号处理函数里不能做复杂操作），主循环每秒检查标志位并重新解析配置文件，解析成功后整体替换（加锁），阈值和周期立即生效；`db_path` 这类已打开资源需重启。

**Q：怎么调试的？**
A：日志带毫秒时间戳和线程 ID；状态服务返回各线程心跳年龄；模拟器可以独立控制温湿度和指令，不需要真实硬件。

**Q：如果要做成产品，还缺什么？**
A：TLS 加密、设备认证、断点续传（本地缓存未发送成功的数据）、远程升级（OTA）、更完善的看门狗（异常自动重启）、资源限制（内存/CPU 配额）。

---

## 九、已知限制

- 舵机用 GPIO 只能模拟"开/关"，真实舵机需要 PWM（可从 pwm sysfs 或 wiringPi 扩展）。
- 本地采集用读文件模拟，未接真实串口（代码结构已预留）。
- 没有 TLS/认证，仅用于学习演示。
- 状态服务已使用 epoll + 固定线程池，最多 64 个并发连接；并发测试与设计说明见 [../docs/status-service-epoll.md](../docs/status-service-epoll.md)。

---

## 十、构建环境

| 项 | 版本 |
|---|---|
| 目标板 | QEMU vexpress-a9（Cortex-A9，512 MB RAM）；另验证 vexpress-a15（Cortex-A15，1 GB） |
| 内核 | Linux 6.18.7 |
| 根文件系统 | Buildroot 2026.08.2（glibc 2.44） |
| 交叉工具链 | arm-buildroot-linux-gnueabihf-gcc 15.3.0 |
| 依赖库 | sqlite 3.x、paho-mqtt-c、cJSON、mosquitto |
| 代码规模 | 约 2000 行 C（含详细中文注释） |

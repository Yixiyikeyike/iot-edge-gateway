# 边缘网关服务器（MQTT → HTTP）

> 运行环境：WSL（Ubuntu 26.04）+ Python 3
> 依赖：paho-mqtt（唯一第三方库）、mosquitto（消息 broker）
> 定位：接收网关 MQTT 上报，维护多设备状态与历史数据，向 Qt 上位机提供 HTTP 接口

---

## 一、它在整个系统里的位置

```
   ┌──────────────┐   MQTT    ┌──────────────┐   HTTP    ┌──────────────┐
   │  ARM 网关     │──────────►│   本服务器    │◄─────────►│  Qt 上位机    │
   │ (QEMU 虚拟机) │◄──────────│  (WSL)       │           │  (Win11)     │
   └──────────────┘  指令下发  └──────────────┘  轮询/控制  └──────────────┘
          │                          ▲
          │ 温湿度采集                 │ 订阅 gw/telemetry、gw/alarm、gw/ack
          ▼                          │ 发布 cmd/actuator
   ┌──────────────┐                  │
   │ 模拟/真实传感器│        ┌─────────┴────────┐
   └──────────────┘        │  mosquitto:1883  │
                           └──────────────────┘
```

**网络地址（实测环境）**

| 角色 | 地址 | 说明 |
|---|---|---|
| QEMU 网关 | `10.0.2.15` | QEMU user-mode NAT 默认分配 |
| 宿主机（WSL） | `10.0.2.2`（网关视角） | 网关通过这个地址访问 broker 和服务器 |
| mosquitto | `0.0.0.0:1883` | 必须监听所有网卡，见"部署"一节 |
| 服务器 HTTP | `0.0.0.0:8000` | Win11 上通过 `http://localhost:8000` 访问 |
| Qt 上位机 | Win11 | 直接 `http://127.0.0.1:8000` 即可（WSL2 端口自动映射） |

---

## 二、消息格式（服务器和网关之间的契约）

### 1) 遥测（网关 → 服务器）

主题：`gw/telemetry`

```json
{
  "device": "stm32-01",
  "temp": 25.3,
  "humi": 60.1,
  "ts": 1795626517,
  "gw_ts": 1795626517,
  "source": "mqtt"
}
```

| 字段 | 含义 |
|---|---|
| device | 数据来自哪个设备 |
| temp / humi | 温度（℃）/ 湿度（%） |
| ts | 采集时间（epoch 秒） |
| gw_ts | 网关转发时间，可算时延 |
| source | `mqtt`（远端设备）或 `local`（网关本地采集） |

### 2) 告警（网关 → 服务器）

主题：`gw/alarm`，QoS 1

```json
{"type":"temp_high","device":"stm32-01","value":44.06,"limit":35,"ts":1795626338,"time":"2026-11-25 11:53:51"}
```

`type` 取值：`temp_high` / `humi_high`

### 3) 指令回执（网关 → 服务器）

主题：`gw/ack`，QoS 1

```json
{"device":"servo","value":60,"result":"ok","ts":1795626518}
```

`result`：`ok` / `error`

### 4) 控制指令（服务器 → 网关）

主题：`cmd/actuator`，QoS 1

```json
{"device":"buzzer","value":1}
```

| device | 含义 | 取值范围 |
|---|---|---|
| `buzzer` | 喇叭 / 蜂鸣器 | 0 停、1 响 |
| `servo` | 舵机 | 0 ~ 180（度） |

---

## 三、HTTP 接口（给 Qt 上位机用）

> 所有接口返回 `application/json`，带 CORS 头，方便浏览器调试。
> 接口中的 `device` 参数是 MQTT 报文里的设备名（例如 `stm32-real-01`）。

### GET `/api/health` —— 健康检查

```json
{"ok": true, "mqtt": true}
```

### GET `/api/devices` —— 设备列表

```json
{
  "items": [
    {
      "id": "stm32-01",
      "online": true,
      "last_seen_ago": 0,
      "temp": 25.1,
      "humi": 60.2,
      "ts": 1795626517,
      "alarm_active": false,
      "alarm": null
    }
  ]
}
```

| 字段 | 说明 |
|---|---|
| `id` | 设备名（来自 `sensor/+/data` 里的 `device`） |
| `online` | 最近 `offline_seconds`（默认 15 秒）内是否收到过数据 |
| `last_seen_ago` | 距最后一次上报的秒数（无数据为 -1） |
| `temp` / `humi` | 温度 / 湿度最新值 |
| `alarm_active` | 是否处于告警展示窗口内 |
| `alarm` | 最近一次告警 `{type,value,limit,ts}` 或 `null` |

### GET `/api/status` —— 完整状态（上位机每秒轮询）

```json
{
  "server_time": 1795626518,
  "mqtt": {"connected": true},
  "gateway": {"online": true, "last_seen_ago": 0, "device_count": 2},
  "devices": [ ... 同 /api/devices 的 items ... ],
  "actuators": {"buzzer": 0, "servo": 0},
  "last_ack": {"device": "servo", "value": 45, "result": "ok", "ts": 1795626518},
  "stats": {"telemetry": 5000, "alarms": 3, "commands": 2, "telemetry_total": 46820}
}
```

- `gateway.online`：任一设备在线就算网关在线（它们都通过同一个 broker 上报）；
- `stats.telemetry`：数据库中的遥测行数（受滚动窗口限制）；
- `stats.telemetry_total`：启动以来累计收到的遥测条数（不随清理减少，用于统计到达率）。

### GET `/api/latest?device=<设备名>` —— 单设备实时值

`device` 省略时取第一个在线设备，没有设备时返回 404：

```json
{
  "device": "stm32-01",
  "temp": 25.14,
  "humi": 63.92,
  "ts": 1795626554,
  "online": true,
  "alarm_active": false,
  "actuators": {"buzzer": 1, "servo": 60}
}
```

### GET `/api/history?device=<设备名>&limit=60` —— 历史遥测

返回某个设备最近的遥测；`device` 省略时返回所有设备的数据。`limit` 最大 500。

```json
{"items": [{"ts": 1795626309, "device": "stm32-01", "temp": 25.12, "humi": 58.1}]}
```

### GET `/api/alarms?device=<设备名>&limit=20` —— 告警历史

`device` 可省略；`limit` 最大 500。

```json
{"items": [{"ts": 1795626338, "type": "temp_high", "device": "stm32-01",
            "value": 45.96, "limit_val": 35.0}]}
```

### GET `/api/commands?limit=20` —— 指令历史及执行结果

```json
{"items": [{"id": 2, "ts": 1795626518, "device": "servo", "value": 60,
            "result": "ok", "ack_ts": 1795626518}]}
```

### POST `/api/control` —— 下发控制指令

请求：

```json
{"device": "buzzer", "value": 1}
```

成功响应（HTTP 200）：

```json
{"ok": true, "command_id": 1,
 "sent": {"device": "buzzer", "value": 1},
 "note": "指令已发给网关，执行结果请轮询 /api/status"}
```

失败响应：

| 情况 | HTTP 码 | 响应 |
|---|---|---|
| device 不是 buzzer/servo | 400 | `{"ok":false,"error":"device 只支持 [...]"}` |
| value 不是整数 | 400 | `{"ok":false,"error":"value 必须是整数"}` |
| servo 超出 0~180 | 400 | `{"ok":false,"error":"servo 的取值范围是 0~180"}` |
| MQTT 未连接 | 503 | `{"ok":false,"error":"MQTT 未连接，指令未发出"}` |

> 返回 `ok:true` 只代表“指令已发布到 MQTT”。网关执行后会发回执，
> `/api/status` 里的 `actuators` 和 `last_ack` 才会变化。

### GET `/` —— 浏览器测试页

不装 Qt 也能验证：页面列出所有设备，显示温湿度、在线/告警状态，并提供喇叭和舵机控制按钮。

---

## 四、目录结构

```
mqtt-http-server/
├── README.md                 本文档
├── requirements.txt          依赖（只有 paho-mqtt）
├── config.json               配置文件（带中文注释）
├── run.sh                    启动脚本
├── deploy/
│   └── mosquitto-lan.conf    broker 配置示例（监听 0.0.0.0）
├── server/
│   ├── __init__.py
│   ├── main.py               入口：初始化、信号、优雅退出
│   ├── config.py             配置加载（JSON + 默认值兜底）
│   ├── state.py              共享状态（温湿度、执行器、网关在线）
│   ├── storage.py            SQLite 轻量存储（遥测/告警/指令）
│   ├── mqtt_bridge.py        MQTT 订阅与下发
│   └── http_api.py           HTTP 路由（标准库 http.server）
└── test/
    ├── fake_gateway.py       模拟网关（不启动 QEMU 就能测）
    └── api_test.sh           用 curl 打一遍所有接口
```

---

## 五、部署与运行

### 1. 安装依赖

```bash
sudo apt install -y python3-paho-mqtt mosquitto mosquitto-clients
# 或者： pip install -r requirements.txt
```

### 2. 让 broker 监听所有网卡（关键）

mosquitto 2.x 默认只监听 `127.0.0.1`，QEMU 里的网关连不上。新建配置：

```bash
sudo tee /etc/mosquitto/conf.d/lan.conf > /dev/null <<'EOF'
listener 1883 0.0.0.0
allow_anonymous true
EOF
sudo systemctl restart mosquitto
ss -lnt | grep 1883        # 应看到 0.0.0.0:1883
```

### 3. 启动服务器

```bash
cd mqtt-http-server
./run.sh                   # 前台运行
# 后台运行：nohup ./run.sh > /tmp/server.log 2>&1 &
```

启动日志：

```
[INFO ] main  : 配置加载完成：HTTP 0.0.0.0:8000，MQTT 127.0.0.1:1883，数据库 data/server.db
[INFO ] mqtt  : MQTT 已连接，开始订阅主题
[INFO ] http  : HTTP 服务已启动：http://0.0.0.0:8000/
```

### 4. 自测（不启动 QEMU）

```bash
# 终端 A：起服务器
./run.sh

# 终端 B：模拟网关上报（每秒一条，温度 25℃ 左右）
python3 -u test/fake_gateway.py --interval 1

# 终端 C：触发告警（温度 45℃）
python3 -u test/fake_gateway.py --high --interval 1

# 终端 D：打一遍所有接口
./test/api_test.sh
```

浏览器打开 `http://localhost:8000/` 可以看到实时数据和四个控制按钮。

### 5. 和真实网关联调

网关默认连 `127.0.0.1:1883`（虚拟机内部），但 broker 在宿主机，所以要改网关配置指向宿主机：

```bash
# 在网关（虚拟机）里执行
sed -i 's|^broker_uri.*|broker_uri = tcp://10.0.2.2:1883|' /etc/gateway.conf
/etc/init.d/S99gateway restart
sensor_sim -H 10.0.2.2 -i 1      # 模拟设备也发到宿主机 broker
```

然后在 Win11 上验证：

```powershell
Invoke-RestMethod http://127.0.0.1:8000/api/status
Invoke-RestMethod http://127.0.0.1:8000/api/control -Method Post `
  -Body '{"device":"servo","value":60}' -ContentType 'application/json'
```

---

## 六、实测结果

### 1) 服务器自测（模拟网关）

```
GET /api/status:
{"gateway":{"online":true,"last_seen_ago":0,"device_count":1},
 "devices":[{"id":"stm32-sim","online":true,"temp":24.1,"humi":60.65,
             "alarm_active":false,"alarm":null}],
 "actuators":{"buzzer":1,"servo":90},
 "last_ack":{"device":"servo","value":90,"result":"ok"}}

POST /api/control {"device":"buzzer","value":1}  → {"ok":true,"command_id":1,...}
POST /api/control {"device":"servo","value":90}  → {"ok":true,"command_id":2,...}

参数校验：非法设备 400，舵机 999 越界 400，不存在的接口 404
```

### 2) 真实网关 + 真实服务器（完整闭环）

**Win11 上执行**（模拟 Qt）：

```powershell
Invoke-RestMethod http://127.0.0.1:8000/api/control -Method Post -Body '{"device":"buzzer","value":1}' ...
Invoke-RestMethod http://127.0.0.1:8000/api/control -Method Post -Body '{"device":"servo","value":60}' ...
```

**服务器返回**：

```
温湿度: 25.13℃ / 60.72%   设备: stm32-01   网关在线: True
蜂鸣器: 1   舵机: 60
最近回执: {"device":"servo","value":60,"result":"ok","ts":1795626518}

指令记录:
  id=2  servo=60  result=ok
  id=1  buzzer=1  result=ok
```

**网关（QEMU 虚拟机）里的实际状态**：

```
$ cat /tmp/actuator_state.json
{"buzzer":1,"servo":60,"led":0}
```

**结论**：`Win11 HTTP → 服务器 → MQTT → 网关 → 执行器 → 回执 → 服务器 → HTTP` 全链路打通。

---

## 七、设计说明

### 1. 为什么用标准库 `http.server` 而不是 Flask？

只有 6 个接口、单客户端、无模板渲染，Flask 带来的主要是路由糖和 WSGI 服务器，收益不大。用标准库的好处：

- 零额外依赖（服务器只有一个第三方库 paho-mqtt），部署简单；
- 可以直接处理 HTTP 协议本身：请求行、Content-Length、状态码、CORS 预检；
- 代码量反而更小（一个文件 300 行覆盖全部接口）。

如果以后接口多、要鉴权、要并发压测，再换 FastAPI 也不迟。

### 2. 线程模型

```
主线程         等信号（SIGINT/SIGTERM），负责优雅退出
paho 网络线程  收 MQTT 消息，回调里写状态 + 落库
HTTP 线程池    每个请求一个线程（ThreadingHTTPServer），读状态 / 写指令
```

共享的东西只有两处：`SharedState`（一把互斥锁）和 `Storage`（一把锁把 SQL 串行化）。
没有复杂的锁顺序，所以不会死锁。QPS 很低，串行化完全够用。

### 3. 为什么网关用"单线程独占数据库"，服务器却用"加锁共享"？

网关是 C 写的，SQLite 连接跨线程要自己管，所以设计成"存储线程独占连接"最稳。
服务器是 Python，请求量小、逻辑简单，用 `check_same_thread=False` + 一把 `Lock` 更省代码。
**两种方案都对，取舍点是"并发压力"和"实现复杂度"。**

### 4. 执行器状态是怎么来的？

服务器的 `actuators` 不是自己猜的，而是**从网关的 `gw/ack` 回执里学来的**：
指令发出去 → 网关执行 → 网关发 `gw/ack {result:ok, value}` → 服务器更新对应外设状态。

局限：如果网关侧因为告警自动响蜂鸣器（不是上位机下的指令），服务器不会知道。
要彻底解决需要网关在状态变化时主动发布一条状态主题——这是后续可扩展点。

### 5. 网关在线判定

用"最后一次收到网关消息的时间"判断：超过 `gateway.offline_seconds`（默认 15 秒）没消息就算离线。
比 TCP 连接状态更可靠——MQTT 连接可能还在，但网关进程已经挂了。

### 6. 存储为什么是"轻量"的

- 遥测保留最近 5000 条、告警/指令各 1000 条（按 id 滚动删除，每 50 条检查一次）；
- SQLite + WAL 模式，掉电也不容易坏；
- 一个文件就是全部数据，拷走就能备份。

---

## 八、已知限制 & 后续

| 限制 | 说明 | 后续怎么改 |
|---|---|---|
| 多网关支持 | 当前只部署一个网关，设备维度已区分（`device`） | 主题/报文增加 gateway ID，状态按网关分组 |
| 无鉴权、无 HTTPS | 内网演示够用 | 加 token 校验；用 `ssl.SSLContext` 包一层 HTTPS |
| 上位机靠轮询 | 1 秒一次 GET，延迟 ≤1 秒 | 改 SSE / WebSocket 做服务端推送 |
| 执行器状态不完整 | 只跟踪"指令下发"导致的变更 | 网关增加 `gw/state` 主题，状态变化主动上报 |
| 无数据补传 | 网关断网期间的数据，服务器收不到 | 网关侧做断点续传（SQLite 标记未上传） |

---

## 九、配置项速查（config.json）

| 配置 | 默认值 | 说明 |
|---|---|---|
| `http.host` / `http.port` | `0.0.0.0` / `8000` | HTTP 监听地址 |
| `mqtt.host` / `mqtt.port` | `127.0.0.1` / `1883` | broker 地址 |
| `mqtt.topics.*` | `gw/telemetry` 等 | 四个主题名，改了两边要同步 |
| `storage.db_path` | `data/server.db` | 数据库文件（相对项目根目录） |
| `storage.telemetry_max_rows` | `5000` | 遥测滚动窗口 |
| `storage.event_max_rows` | `1000` | 告警/指令滚动窗口 |
| `gateway.offline_seconds` | `15` | 多久没消息算网关离线 |

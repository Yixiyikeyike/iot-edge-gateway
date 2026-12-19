# 多设备支持设计说明

> 网关、服务器、上位机均按设备维度处理数据，可接入任意多个远端 MQTT 传感器设备。
> 本文说明设计要点、协议和运行方式。

## 一、设计概览

| 部分 | 改动 |
|---|---|
| **网关** | 新增设备注册表（`src/device.c`）：每个 MCU 一份最新值、最后活跃、告警冷却；阈值可按设备覆盖；状态服务返回设备数组 |
| **服务器** | 状态/存储/HTTP 接口全部按设备维度：新增 `/api/devices`，`/api/status` 返回 `devices[]`，历史/告警支持 `?device=` |
| **上位机** | 顶部设备下拉框；新增"选中设备实时数据"表格；曲线按设备切换；支持 `--device` 启动参数 |

**没有变的**：MQTT 主题名、遥测报文格式、控制指令格式（喇叭/舵机仍是网关本体执行器）。

## 二、协议（保持向后兼容）

上行遥测（不变）：

```json
{"device":"stm32-01","temp":25.3,"humi":60.1,"ts":1796469292,"gw_ts":1796469292,"source":"mqtt"}
```

网关转发/服务器落库都带 `device`，所以多设备不需要改主题——`sensor/+/data` 的通配符本来就能收所有设备。

告警（带设备名）：

```json
{"type":"temp_high","device":"stm32-02","value":45.1,"limit":35,"ts":...}
```

控制指令（不变，执行器在网关本体）：

```json
{"device":"buzzer","value":1}
```

## 三、网关的设备注册表

`src/device.c`：

```c
typedef struct {
    char          id[32];
    measurement_t last;       /* 该设备最新数据 */
    time_t        last_seen;  /* 最后活跃（服务器时间） */
    time_t        last_alarm; /* 该设备上次告警（独立冷却） */
    int           has_data;
} gw_device_t;
```

- 固定数组 `GW_MAX_DEVICES = 64`，线性查找，无 malloc；
- 设备第一次上报时自动注册（日志打印"新设备接入"）；
- 告警线程遍历所有设备，每个设备用自己的阈值和冷却窗口；
- 在线判定：`now - last_seen <= device_timeout_seconds`（默认 15 秒）。

配置新增：

```ini
device_timeout_seconds = 15
# 按设备覆盖阈值（可选）
device.freezer-01.temp_max = 10.0
device.warehouse-02.temp_max = 45.0
```

## 四、HTTP 接口（服务器）

| 接口 | 说明 |
|---|---|
| `GET /api/devices` | 设备列表：id、online、last_seen_ago、temp、humi、alarm_active |
| `GET /api/status` | 完整快照：`devices[]` + `actuators` + `gateway` + `stats` |
| `GET /api/latest?device=X` | 指定设备的实时值（不传则取第一个在线设备） |
| `GET /api/history?device=X&limit=N` | 指定设备的历史遥测 |
| `GET /api/alarms?device=X&limit=N` | 告警历史（device 可省略） |
| `POST /api/control` | 控制网关执行器（不变） |

`/api/status` 的 devices 元素：

```json
{
  "id": "stm32-02",
  "online": true,
  "last_seen_ago": 0,
  "temp": 44.0,
  "humi": 56.4,
  "ts": 1796469592,
  "alarm_active": true,
  "alarm": {"type":"temp_high","value":44.5,"limit":35,"ts":...}
}
```

## 五、上位机

- 顶部 `设备` 下拉框：从 `/api/status` 的 `devices[]` 自动填充，新设备出现自动添加；
- “选中设备实时数据”表格：温度、湿度、最后更新时间、在线/告警状态；
- 曲线：每个设备各留 120 个样本，切换下拉框立刻切换曲线；
- `查询历史`：按当前设备调用 `/api/history?device=X`；
- `导出 CSV`：导出当前设备的数据（文件名带设备名）；
- 报警规则：对每个设备分别判断（A 设备超温不影响 B 设备状态），喇叭是网关本体的，任一设备触发即响；
- 启动参数：`EdgeGatewayUpper.exe --device stm32-02` 可直接选中某设备（演示用）。

## 六、运行与验证

```bash
# WSL：broker + 服务器
mosquitto -c /tmp/mosq.conf -d          # 监听 0.0.0.0:1883
cd ~/server && ./run.sh

# QEMU 网关（镜像已包含多设备支持）
cd ~/buildroot-lab/vexpress-a9/images && ./start-qemu.sh --serial-only

# 虚拟机内启动 3 个模拟 MCU（client_id 自动按设备名区分）
sensor_sim -H 10.0.2.2 -d stm32-01 -i 2 &
sensor_sim -H 10.0.2.2 -d stm32-02 -t 45 -i 2 &
sensor_sim -H 10.0.2.2 -d esp32-03 -t 18 -u 45 -i 2 &
```

预期：

```bash
curl -s http://127.0.0.1:8000/api/devices
# 4 个设备（含网关本地的 local-sim），全部 online
```

## 七、踩到的坑（值得记录）

1. **多个模拟设备共用 MQTT client_id**：broker 会把旧连接顶掉，表现为"设备轮流离线"。
   修复：`sensor_sim` 的 client_id 改为 `sensor-sim-<设备名>`（`fake_gateway.py` 同理）。
2. **"最新值"原来是全局单例**：多设备会互相覆盖。改为设备注册表后，状态服务和告警都按设备读。
3. **告警冷却是全局的**：A 设备报警会把 B 设备的告警吞掉。改为每设备一份 `last_alarm`。
4. **存储索引只有 `ts`**：按设备查历史会全表扫。补了 `(device, ts)` 复合索引。

## 八、已知限制

- `GW_MAX_DEVICES = 64`：超出会拒绝新设备并打警告（可调）；
- 设备离线只体现在状态里，网关不会主动发"离线告警"；
- 控制指令仍然只针对网关本体执行器，不支持"指定某台 MCU 的舵机"（需要给 MCU 增加订阅主题）；
- 数据库滚动清理仍是全局条数，不是按设备保留。

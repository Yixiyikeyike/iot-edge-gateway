"""
state.py —— 共享状态（多设备版）

与单设备版的区别：
    以前只有“一条最新数据”，现在按设备维护一个字典：
        device_id -> {温度, 湿度, 采集时间, 最后活跃, 最近告警}

    MQTT 回调线程写、HTTP 线程读，用一把锁保护。
    数据量很小（几十个设备 × 几个数字），锁竞争可以忽略。

设计取舍：
    没有做环形缓冲、没有把历史放在内存里——历史查询走 SQLite。
    内存里只保留“每个设备的最新值”，供上位机做实时显示。
"""

import threading
import time


class SharedState:
    # 告警“活跃”保持时间：让界面上的告警状态停留一会儿，避免一闪而过
    ALARM_HOLD_SECONDS = 10

    def __init__(self, offline_seconds: int = 15):
        self._lock = threading.Lock()
        self._offline_seconds = offline_seconds

        # device_id -> {
        #   "temp", "humi", "ts", "last_seen",
        #   "alarm": {"type","value","limit","ts"} or None
        # }
        self._devices = {}

        self._last_ack = None
        self._mqtt_connected = False

        # 网关本体的两个执行器（与设备无关，指令回执里学到）
        self._actuators = {"buzzer": 0, "servo": 0}

        # 累计收到的遥测条数（压测时用于和"发送数"对比算到达率；
        # 不随滚动清理而减少，和数据库行数不是一回事）
        self._telemetry_total = 0

    # ---------- MQTT 连接状态 ----------

    def set_mqtt_connected(self, connected: bool):
        with self._lock:
            self._mqtt_connected = connected

    # ---------- 数据更新（由 MQTT 回调调用） ----------

    def _ensure_locked(self, device: str) -> dict:
        """取得（或创建）某设备的条目；调用者必须持锁。"""
        item = self._devices.get(device)
        if item is None:
            item = {
                "temp": None,
                "humi": None,
                "ts": None,
                "last_seen": 0.0,
                "alarm": None,
            }
            self._devices[device] = item
        return item

    def update_telemetry(self, device: str, temp: float, humi: float, ts: int):
        """收到某个设备的遥测：更新它的最新值。"""
        with self._lock:
            item = self._ensure_locked(device)
            item["temp"] = float(temp)
            item["humi"] = float(humi)
            item["ts"] = int(ts)
            item["last_seen"] = time.time()
            self._telemetry_total += 1

    def telemetry_total(self) -> int:
        """累计收到的遥测条数（压测统计用）。"""
        with self._lock:
            return self._telemetry_total

    def update_alarm(self, device: str, alarm_type: str,
                     value: float, limit: float, ts: int):
        """收到某个设备的告警。"""
        with self._lock:
            item = self._ensure_locked(device)
            item["alarm"] = {
                "type": alarm_type,
                "value": float(value),
                "limit": float(limit),
                "ts": int(ts),
            }
            item["last_seen"] = time.time()

    def update_ack(self, device: str, value: int, result: str, ts: int):
        """
        收到指令回执（执行器在网关本体上，与设备维度无关）。

        result == "ok" 时同步更新执行器状态，供上位机显示。
        """
        with self._lock:
            self._last_ack = {
                "device": device,
                "value": int(value),
                "result": result,
                "ts": int(ts),
            }
            if result == "ok" and device in self._actuators:
                self._actuators[device] = int(value)

    # ---------- 查询（由 HTTP 线程调用） ----------

    def device_list(self):
        """
        返回设备列表（按设备名排序），每项包含实时值、在线状态、告警状态。
        这是上位机下拉框和表格的数据来源。
        """
        now = time.time()
        with self._lock:
            result = []
            for device_id in sorted(self._devices.keys()):
                item = self._devices[device_id]
                last_seen = item["last_seen"] or 0.0
                online = (last_seen > 0
                          and (now - last_seen) <= self._offline_seconds)

                alarm = item["alarm"]
                alarm_active = bool(
                    alarm and (now - alarm["ts"]) <= self.ALARM_HOLD_SECONDS
                )

                result.append({
                    "id": device_id,
                    "online": online,
                    "last_seen_ago": int(now - last_seen) if last_seen > 0 else -1,
                    "temp": item["temp"],
                    "humi": item["humi"],
                    "ts": item["ts"],
                    "alarm_active": alarm_active,
                    "alarm": alarm,
                })
            return result

    def get_device(self, device_id: str):
        """查询单个设备；不存在返回 None。"""
        for item in self.device_list():
            if item["id"] == device_id:
                return item
        return None

    def first_online_device(self):
        """没有指定设备时，默认取第一个在线的设备。"""
        for item in self.device_list():
            if item["online"]:
                return item
        return None

    def snapshot(self) -> dict:
        """
        给 /api/status 用的完整快照：设备数组 + 网关执行器 + 最近回执。
        """
        now = time.time()
        devices = self.device_list()

        # 网关在线 = 至少有一个设备在线（它们都通过同一个 broker 上报）
        gateway_online = any(d["online"] for d in devices)
        last_seen_ago = -1
        if devices:
            seen = [d["last_seen_ago"] for d in devices if d["last_seen_ago"] >= 0]
            if seen:
                last_seen_ago = min(seen)

        with self._lock:
            return {
                "server_time": int(now),
                "mqtt": {"connected": self._mqtt_connected},
                "gateway": {
                    "online": gateway_online,
                    "last_seen_ago": last_seen_ago,
                    "device_count": len(devices),
                },
                "devices": devices,
                "actuators": dict(self._actuators),
                "last_ack": self._last_ack,
            }

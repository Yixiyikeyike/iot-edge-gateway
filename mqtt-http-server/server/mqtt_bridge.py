"""
mqtt_bridge.py —— MQTT 桥接模块

职责：
    1. 连接 broker，断线自动重连（paho 自带 loop_start + reconnect_delay）
    2. 订阅网关发布的三个主题：
           gw/telemetry  遥测（温湿度）
           gw/alarm      告警
           gw/ack        控制指令回执
    3. 向下发主题 cmd/actuator 发布控制指令（给上位机按钮用）

数据流：
    网关 --MQTT--> 本模块 --写共享状态 + 落库--> HTTP 模块 --HTTP--> Qt 上位机

关于 paho-mqtt 的版本：
    这里用的是 paho-mqtt 2.x 的新回调 API（CallbackAPIVersion.VERSION2），
    回调参数比 1.x 多了 reason_code / properties。
    回调函数都写了正确的参数列表，requirements.txt 里锁定了 >=2.0 的版本。
"""

import json
import logging
import time

import paho.mqtt.client as mqtt

logger = logging.getLogger("mqtt")


class MqttBridge:
    def __init__(self, cfg, state, storage):
        self._cfg = cfg
        self._state = state
        self._storage = storage

        # CallbackAPIVersion.VERSION2 表示使用 2.x 的回调签名
        self._client = mqtt.Client(
            mqtt.CallbackAPIVersion.VERSION2,
            client_id=cfg.mqtt_client_id,
            protocol=mqtt.MQTTv311,
        )

        # 如果配置里写了用户名密码就启用认证（本项目默认不启用）
        if cfg.mqtt_username:
            self._client.username_pw_set(cfg.mqtt_username, cfg.mqtt_password)

        self._client.on_connect = self._on_connect
        self._client.on_message = self._on_message
        self._client.on_disconnect = self._on_disconnect

        # 断线重连退避：1 秒起，最多 5 秒
        self._client.reconnect_delay_set(min_delay=1, max_delay=5)

    # ---------- 生命周期 ----------

    def start(self):
        """
        连接 broker 并启动 paho 自己的网络线程（loop_start）。
        注意：这里不阻塞，连不上也不会抛异常，paho 会在后台一直重试。
        """
        logger.info("连接 MQTT broker %s:%s ...", self._cfg.mqtt_host, self._cfg.mqtt_port)
        self._client.connect_async(self._cfg.mqtt_host, self._cfg.mqtt_port,
                                   self._cfg.mqtt_keepalive)
        self._client.loop_start()

    def stop(self):
        self._client.loop_stop()
        self._client.disconnect()

    # ---------- 回调 ----------

    def _on_connect(self, client, userdata, flags, reason_code, properties=None):
        """连接成功（或重连成功）后订阅主题。"""
        if reason_code != 0:
            logger.error("MQTT 连接失败，原因码 %s", reason_code)
            return

        logger.info("MQTT 已连接，开始订阅主题")
        # QoS 1：至少送达一次，遥测量大时也可以降到 0
        client.subscribe([
            (self._cfg.topic_telemetry, 1),
            (self._cfg.topic_alarm, 1),
            (self._cfg.topic_ack, 1),
        ])
        self._state.set_mqtt_connected(True)

    def _on_disconnect(self, client, userdata, disconnect_flags, reason_code, properties=None):
        """断开连接：更新状态，paho 的 loop 会自动重连。"""
        logger.warning("MQTT 连接断开（原因码 %s），等待自动重连", reason_code)
        self._state.set_mqtt_connected(False)

    def _on_message(self, client, userdata, msg):
        """
        收到消息：按主题分发。

        所有解析都包在 try/except 里——服务器不能因为收到一条畸形报文就崩掉。
        """
        try:
            payload = json.loads(msg.payload.decode("utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError) as exc:
            logger.warning("收到非 JSON 报文（主题 %s）：%s", msg.topic, exc)
            return

        if msg.topic == self._cfg.topic_telemetry:
            self._handle_telemetry(payload)
        elif msg.topic == self._cfg.topic_alarm:
            self._handle_alarm(payload)
        elif msg.topic == self._cfg.topic_ack:
            self._handle_ack(payload)
        else:
            logger.debug("忽略未订阅主题的消息：%s", msg.topic)

    # ---------- 各类消息处理 ----------

    def _handle_telemetry(self, payload: dict):
        """遥测：{"device":"stm32-01","temp":25.3,"humi":60.1,"ts":...}"""
        device = str(payload.get("device", "unknown"))
        temp = payload.get("temp")
        humi = payload.get("humi")

        # 字段缺失或类型不对就丢弃，避免把 None 写进数据库
        if not isinstance(temp, (int, float)) or not isinstance(humi, (int, float)):
            logger.warning("遥测数据字段不完整，已忽略：%s", payload)
            return

        ts = int(payload.get("ts") or time.time())

        # 1) 更新内存状态（给 HTTP 实时查询）
        self._state.update_telemetry(device, temp, humi, ts)

        # 2) 落库（历史查询）
        self._storage.add_telemetry(ts, device, float(temp), float(humi))

        logger.debug("遥测 %s 温度=%.1f 湿度=%.1f", device, temp, humi)

    def _handle_alarm(self, payload: dict):
        """告警：{"type":"temp_high","device":"stm32-01","value":44.1,"limit":35,"ts":...}"""
        alarm_type = str(payload.get("type", "unknown"))
        device = str(payload.get("device", "unknown"))
        value = payload.get("value")
        limit_value = payload.get("limit")

        if not isinstance(value, (int, float)) or not isinstance(limit_value, (int, float)):
            logger.warning("告警数据字段不完整，已忽略：%s", payload)
            return

        ts = int(payload.get("ts") or time.time())

        self._state.update_alarm(device, alarm_type, float(value), float(limit_value), ts)
        self._storage.add_alarm(ts, alarm_type, device,
                                float(value), float(limit_value))

        logger.warning("收到告警：设备=%s %s 当前 %.1f 阈值 %.1f",
                       device, alarm_type, value, limit_value)

    def _handle_ack(self, payload: dict):
        """回执：{"device":"buzzer","value":1,"result":"ok","ts":...}"""
        device = str(payload.get("device", ""))
        value = payload.get("value")
        result = str(payload.get("result", "unknown"))

        if value is None or not device:
            logger.warning("回执数据字段不完整，已忽略：%s", payload)
            return

        ts = int(payload.get("ts") or time.time())

        self._state.update_ack(device, int(value), result, ts)
        self._storage.update_command_ack(device, result, ts)

        logger.info("指令回执：%s=%s 结果=%s", device, value, result)

    # ---------- 下发指令 ----------

    def publish_command(self, device: str, value: int) -> bool:
        """
        把控制指令发给网关（主题 cmd/actuator）。

        返回 True 表示"已经交给 paho 发送"，不代表网关已执行；
        真正的执行结果要等网关回执 gw/ack，会体现在 /api/status 里。
        """
        payload = json.dumps({"device": device, "value": value})
        info = self._client.publish(self._cfg.topic_command, payload, qos=1)

        if info.rc != mqtt.MQTT_ERR_SUCCESS:
            logger.error("发布控制指令失败，错误码 %s", info.rc)
            return False

        logger.info("已下发指令：%s=%s", device, value)
        return True

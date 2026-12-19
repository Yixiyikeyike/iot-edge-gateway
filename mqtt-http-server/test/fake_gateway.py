#!/usr/bin/env python3
"""
fake_gateway.py —— 模拟网关（不需要启动 QEMU 就能测服务器）

它做三件事，和真实网关的行为对齐：
    1. 每隔 N 秒往 gw/telemetry 发一条温湿度
    2. 温度超过阈值时往 gw/alarm 发告警（带 30 秒冷却，和真实网关一致）
    3. 订阅 cmd/actuator，收到指令后打印，并往 gw/ack 发一条回执

用法：
    python3 test/fake_gateway.py                  # 正常温度
    python3 test/fake_gateway.py --high           # 高温，用来触发告警
    python3 test/fake_gateway.py --interval 1     # 每秒一条

这样在写 Qt 上位机之前，就能先把服务器和接口调通。
"""

import argparse
import json
import random
import signal
import sys
import time

import paho.mqtt.client as mqtt

running = True


def handle_signal(signum, frame):
    global running
    running = False


class FakeGateway:
    def __init__(self, host, port, device, interval, base_temp, base_humi, high):
        self.device = device
        self.interval = interval
        self.base_temp = base_temp
        self.base_humi = base_humi
        self.high = high

        # 模拟的执行器状态，收到指令后更新
        self.buzzer = 0
        self.servo = 0
        self.last_alarm_ts = 0

        self.client = mqtt.Client(
            mqtt.CallbackAPIVersion.VERSION2,
            # client_id 必须唯一：多个模拟设备同时运行时，
            # 用同一个 id 会被 broker 互相顶掉（表现成“轮流掉线”）。
            client_id=f"fake-gateway-{device}",
            protocol=mqtt.MQTTv311,
        )
        self.client.on_connect = self._on_connect
        self.client.on_message = self._on_message
        self.client.connect(host, port, 30)

    def _on_connect(self, client, userdata, flags, reason_code, properties=None):
        print(f"[模拟网关] 已连接 broker，原因码 {reason_code}")
        client.subscribe("cmd/actuator", 1)

    def _on_message(self, client, userdata, msg):
        """收到控制指令：打印、更新状态、发回执。"""
        try:
            cmd = json.loads(msg.payload.decode("utf-8"))
        except json.JSONDecodeError:
            print(f"[模拟网关] 收到非 JSON 指令：{msg.payload}")
            return

        device = cmd.get("device")
        value = cmd.get("value")
        print(f"[模拟网关] 收到指令 {device}={value}")

        result = "ok"
        if device == "buzzer":
            self.buzzer = int(value)
        elif device == "servo":
            self.servo = int(value)
        else:
            result = "error"

        # 回执：和真实网关格式一致
        ack = {
            "device": device,
            "value": value,
            "result": result,
            "ts": int(time.time()),
        }
        self.client.publish("gw/ack", json.dumps(ack), qos=1)
        print(f"[模拟网关] 已回执：{ack}")

    def run(self):
        self.client.loop_start()
        print(f"[模拟网关] 开始上报：温度基准 {self.base_temp}，湿度基准 {self.base_humi}，"
              f"每 {self.interval} 秒一条")

        while running:
            # 在基准值附近抖动，看起来像真实传感器
            temp = round(self.base_temp + random.uniform(-1.0, 1.0), 2)
            humi = round(self.base_humi + random.uniform(-4.0, 4.0), 2)

            telemetry = {
                "device": self.device,
                "temp": temp,
                "humi": humi,
                "ts": int(time.time()),
                "source": "fake",
            }
            self.client.publish("gw/telemetry", json.dumps(telemetry), qos=0)
            print(f"[模拟网关] 遥测 {temp}℃ / {humi}%")

            # 温度超过 35℃ 就发告警，30 秒冷却（与真实网关逻辑一致）
            now = time.time()
            if temp > 35 and now - self.last_alarm_ts > 30:
                alarm = {
                    "type": "temp_high",
                    "device": self.device,
                    "value": temp,
                    "limit": 35,
                    "ts": int(now),
                    "time": time.strftime("%Y-%m-%d %H:%M:%S"),
                }
                self.client.publish("gw/alarm", json.dumps(alarm), qos=1)
                print(f"[模拟网关] !!! 告警 {alarm}")
                self.last_alarm_ts = now

            time.sleep(self.interval)

        self.client.loop_stop()
        self.client.disconnect()
        print("[模拟网关] 已退出")


def main():
    parser = argparse.ArgumentParser(description="模拟网关")
    parser.add_argument("--host", default="127.0.0.1", help="broker 地址")
    parser.add_argument("--port", type=int, default=1883, help="broker 端口")
    parser.add_argument("--device", default="stm32-sim", help="设备名")
    parser.add_argument("--interval", type=float, default=2.0, help="上报间隔（秒）")
    parser.add_argument("--base-temp", type=float, default=25.0, help="温度基准")
    parser.add_argument("--base-humi", type=float, default=60.0, help="湿度基准")
    parser.add_argument("--high", action="store_true",
                        help="高温模式（温度基准设为 45℃，用于触发告警）")
    args = parser.parse_args()

    signal.signal(signal.SIGINT, handle_signal)
    signal.signal(signal.SIGTERM, handle_signal)

    base_temp = 45.0 if args.high else args.base_temp

    gw = FakeGateway(args.host, args.port, args.device, args.interval,
                     base_temp, args.base_humi, args.high)
    gw.run()
    return 0


if __name__ == "__main__":
    sys.exit(main())

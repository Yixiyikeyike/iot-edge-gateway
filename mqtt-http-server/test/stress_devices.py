#!/usr/bin/env python3
"""
stress_devices.py —— 多设备 MQTT 压测发布器

用途：模拟 N 个 STM32 设备，按指定频率往 sensor/<device>/data 发温湿度，
      用来测网关 / 服务器 / broker 在多少设备、多少流量下仍然稳定。

特点：
    - 一个进程即可（内部可选多个 MQTT client，模拟多连接）
    - 每个设备独立的 topic 和 device 字段，互不干扰
    - 可指定一部分设备"超温"（--hot），用来压告警路径
    - 统计"实际发出的条数"，和服务器 /api/status 的 telemetry_total 对比算到达率

用法：
    python3 -u stress_devices.py --devices 64 --rate 1 --duration 60
    python3 -u stress_devices.py --devices 128 --rate 2 --duration 300 --clients 4
    python3 -u stress_devices.py --devices 64 --rate 1 --duration 60 --hot 0.5

参数：
    --devices   设备数（默认 64）
    --rate      每台设备每秒发几条（默认 1）
    --duration  持续秒数（默认 60）
    --clients   用几个 MQTT 连接（默认 1）
    --hot       超温设备比例（默认 0，全部正常温度）
    --qos       发布 QoS（默认 0，和 sensor_sim 一致）
    --prefix    设备名前缀（默认 dev）
    --sent-file 结束时把发送统计写到这个文件（JSON）
"""

import argparse
import json
import random
import signal
import sys
import time

import paho.mqtt.client as mqtt

running = True


def on_signal(signum, frame):
    global running
    running = False


def main():
    ap = argparse.ArgumentParser(description="多设备 MQTT 压测发布器")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=1883)
    ap.add_argument("--devices", type=int, default=64)
    ap.add_argument("--rate", type=float, default=1.0, help="每台设备每秒发几条")
    ap.add_argument("--duration", type=float, default=60.0)
    ap.add_argument("--clients", type=int, default=1)
    ap.add_argument("--hot", type=float, default=0.0, help="超温设备比例 0~1")
    ap.add_argument("--qos", type=int, default=0, choices=(0, 1))
    ap.add_argument("--prefix", default="dev")
    ap.add_argument("--sent-file", default="")
    args = ap.parse_args()

    signal.signal(signal.SIGINT, on_signal)
    signal.signal(signal.SIGTERM, on_signal)

    devices = [f"{args.prefix}-{i+1:03d}" for i in range(args.devices)]
    hot_count = int(len(devices) * args.hot)

    # 每个设备的基准温度（多数 25℃，前 hot_count 个 42℃ 触发告警）
    base_temps = [42.0 if i < hot_count else 25.0 for i in range(len(devices))]
    base_humi = [60.0] * len(devices)

    # 建立 MQTT 客户端（每个 client 用唯一 client_id，避免互相顶掉）
    clients = []
    for ci in range(args.clients):
        c = mqtt.Client(
            mqtt.CallbackAPIVersion.VERSION2,
            client_id=f"stress-{ci}-{int(time.time())}",
            protocol=mqtt.MQTTv311,
        )
        # 压测时限制队列长度，避免内存无限增长（默认不限）
        c.max_queued_messages_set(10000)
        c.max_inflight_messages_set(1000)
        c.connect(args.host, args.port, keepalive=30)
        c.loop_start()
        clients.append(c)

    # 设备 i 用第 i % clients 个连接
    device_client = [clients[i % len(clients)] for i in range(len(devices))]

    interval = 1.0 / args.rate if args.rate > 0 else 1.0
    start = time.monotonic()
    due = [start + (i % max(1, args.devices)) * interval / max(1, args.devices)
           for i in range(len(devices))]
    end = start + args.duration

    sent = 0
    errors = 0
    last_report = start

    print(f"[压测] 设备={args.devices} 每设备={args.rate}条/秒 总速率≈{args.devices*args.rate:.1f}条/秒 "
          f"持续={args.duration}s 连接数={args.clients} 超温比例={args.hot}", flush=True)

    while running and time.monotonic() < end:
        now = time.monotonic()

        for i, dev in enumerate(devices):
            if due[i] > now:
                continue

            temp = base_temps[i] + random.uniform(-1.0, 1.0)
            humi = base_humi[i] + random.uniform(-4.0, 4.0)
            payload = json.dumps({
                "device": dev,
                "temp": round(temp, 2),
                "humi": round(humi, 2),
                "ts": int(time.time()),
            }, separators=(",", ":"))

            info = device_client[i].publish(f"sensor/{dev}/data", payload, qos=args.qos)
            if info.rc != mqtt.MQTT_ERR_SUCCESS:
                errors += 1
            else:
                sent += 1

            # 下一次到期时间；若落后太多就追到"现在+间隔"，避免累积爆发
            due[i] += interval
            if due[i] < now:
                due[i] = now + interval

        if now - last_report >= 5.0:
            elapsed = now - start
            print(f"[压测] {elapsed:5.1f}s 已发={sent} 错误={errors} "
                  f"实际速率={sent/elapsed if elapsed > 0 else 0:.1f}条/秒", flush=True)
            last_report = now

        # 小睡，避免忙等占满 CPU
        time.sleep(0.002)

    elapsed = time.monotonic() - start

    # 把统计写到文件，方便和服务器 telemetry_total 对比
    result = {
        "devices": args.devices,
        "rate_per_device": args.rate,
        "duration": round(elapsed, 1),
        "sent": sent,
        "errors": errors,
        "avg_rate": round(sent / elapsed, 1) if elapsed > 0 else 0,
    }
    if args.sent_file:
        with open(args.sent_file, "w", encoding="utf-8") as f:
            json.dump(result, f)

    print(f"[压测] 结束: 发送={sent} 错误={errors} 耗时={elapsed:.1f}s "
          f"平均={sent/elapsed if elapsed > 0 else 0:.1f}条/秒", flush=True)

    for c in clients:
        c.loop_stop()
        c.disconnect()

    return 0


if __name__ == "__main__":
    sys.exit(main())

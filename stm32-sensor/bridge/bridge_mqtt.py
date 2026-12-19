#!/usr/bin/env python3
"""bridge_mqtt.py —— STM32 串口 -> MQTT 桥接脚本

STM32 通过 USART1（PA9/PA10）接到 USB-TTL，每秒输出一行：
    {"device":"stm32-real-01","temp_mc":25310,"humi_mc":0}

本脚本在 PC（Windows）上运行：
    COM3（CH340） -> 解析 JSON -> publish 到 MQTT 的 sensor/<device>/data
    -> broker(127.0.0.1:1883) -> 网关 -> 服务器 -> Qt 上位机

说明：
    - 温度在 MCU 端用“毫摄氏度”整数发送，避免 MCU 上格式化浮点；这里再 /1000
    - 网关目前要求 temp/humi 都是数字，热敏模块没有湿度，所以 humi 固定发 0
    - 网关会用自己的到达时间覆盖 ts，所以 ts 带不带都行，这里补上方便抓包
    - 支持 --stdin：不接串口时从标准输入读同样的 JSON 行，用来测试链路

依赖（Windows 上）：
    pip install pyserial paho-mqtt

用法：
    python bridge_mqtt.py --port COM3 --broker 127.0.0.1 --mqtt-port 1883
    echo '{"device":"stm32-real-01","temp_mc":25310,"humi_mc":0}' | python bridge_mqtt.py --stdin
"""

import argparse
import json
import sys
import time

try:
    import paho.mqtt.client as mqtt
except ImportError:
    print("缺少 paho-mqtt，请先执行：pip install paho-mqtt", file=sys.stderr)
    sys.exit(1)

# Windows 控制台默认可能是 GBK；串口里偶尔有非 UTF-8 噪声，
# 打印时用 replace 避免抛 UnicodeEncodeError 把桥接循环打断
try:
    sys.stdout.reconfigure(errors="replace")
    sys.stderr.reconfigure(errors="replace")
except Exception:
    pass


def parse_args():
    ap = argparse.ArgumentParser(description="STM32 串口 -> MQTT 桥接")
    ap.add_argument("--port", default="COM3", help="串口号，例如 COM3")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--broker", default="127.0.0.1")
    ap.add_argument("--mqtt-port", type=int, default=1883)
    ap.add_argument("--stdin", action="store_true", help="从标准输入读 JSON 行（调试用）")
    ap.add_argument("--dry-run", action="store_true", help="只打印不发布 MQTT")
    ap.add_argument("--device", default="", help="强制覆盖 JSON 里的 device 字段")
    ap.add_argument("--qos", type=int, default=0, choices=(0, 1))
    return ap.parse_args()


def make_publisher(args):
    """连接 MQTT，返回 client（dry-run 时返回 None）。"""
    if args.dry_run:
        return None

    client = mqtt.Client(
        mqtt.CallbackAPIVersion.VERSION2,
        client_id=f"bridge-stm32-{int(time.time())}",
        protocol=mqtt.MQTTv311,
    )

    def on_connect(c, userdata, flags, reason_code, properties=None):
        print(f"[MQTT] 已连接 {args.broker}:{args.mqtt_port} rc={reason_code}", flush=True)

    def on_disconnect(c, userdata, flags, reason_code, properties=None):
        print(f"[MQTT] 断开 rc={reason_code}，paho 会自动重连", flush=True)

    client.on_connect = on_connect
    client.on_disconnect = on_disconnect
    client.reconnect_delay_set(min_delay=1, max_delay=10)
    client.connect(args.broker, args.mqtt_port, keepalive=30)
    client.loop_start()
    return client


def handle_line(line, client, args):
    line = line.strip()
    if not line:
        return

    try:
        obj = json.loads(line)
    except Exception:
        print(f"[跳过] 不是 JSON: {line}", flush=True)
        return

    if "temp_mc" not in obj:
        print(f"[跳过] 没有 temp_mc 字段: {line}", flush=True)
        return

    device = args.device or obj.get("device", "stm32-real-01")
    temp = float(obj["temp_mc"]) / 1000.0
    humi = float(obj.get("humi_mc", 0)) / 1000.0

    payload = {
        "device": device,
        "temp": round(temp, 3),
        "humi": round(humi, 3),
        "ts": int(time.time()),
    }
    topic = f"sensor/{device}/data"
    text = json.dumps(payload, separators=(",", ":"))

    if client is None:
        print(f"[dry-run] {topic} {text}", flush=True)
    else:
        info = client.publish(topic, text, qos=args.qos)
        if info.rc != mqtt.MQTT_ERR_SUCCESS:
            print(f"[发布失败] rc={info.rc} {text}", flush=True)
        else:
            print(f"[发布] {topic} {text}", flush=True)


def main():
    args = parse_args()
    client = make_publisher(args)

    if args.stdin:
        print("[桥接] 从标准输入读取 JSON 行", flush=True)
        for line in sys.stdin:
            handle_line(line, client, args)
        if client is not None:
            client.loop_stop()
            client.disconnect()
        return 0

    try:
        import serial
    except ImportError:
        print("缺少 pyserial，请先执行：pip install pyserial", file=sys.stderr)
        return 2

    print(f"[桥接] 打开 {args.port} {args.baud} 8N1，broker={args.broker}:{args.mqtt_port}", flush=True)
    while True:
        try:
            with serial.Serial(args.port, args.baud, timeout=1) as ser:
                while True:
                    raw = ser.readline()
                    if not raw:
                        continue
                    # 串口里可能混入启动噪声/乱码，忽略无法解码的字节即可
                    text = raw.decode("utf-8", errors="ignore")
                    handle_line(text, client, args)
        except KeyboardInterrupt:
            print("\n[桥接] 用户中断", flush=True)
            break
        except Exception as e:
            print(f"[串口错误] {e}，2 秒后重试", flush=True)
            time.sleep(2)

    if client is not None:
        client.loop_stop()
        client.disconnect()
    return 0


if __name__ == "__main__":
    sys.exit(main())

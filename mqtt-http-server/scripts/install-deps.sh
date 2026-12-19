#!/bin/bash
export DEBIAN_FRONTEND=noninteractive

echo "=== 安装依赖 ==="
apt-get install -y python3-paho-mqtt mosquitto mosquitto-clients 2>&1 | tail -8

echo ""
echo "=== 验证 ==="
python3 -c 'import paho.mqtt.client as m; print("paho-mqtt 可用")'
mosquitto -h 2>&1 | head -1
which mosquitto_pub mosquitto_sub

echo ""
echo "=== mosquitto 服务状态 ==="
systemctl is-active mosquitto 2>/dev/null || echo "  (systemctl 不可用或未启动)"
ss -lnt 2>/dev/null | grep 1883 || echo "  1883 未监听"

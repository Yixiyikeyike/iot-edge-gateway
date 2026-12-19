#!/bin/bash
echo "=== Python ==="
python3 --version
which python3

echo ""
echo "=== 是否已装 paho-mqtt ==="
python3 -c "import paho.mqtt.client as m; print('paho-mqtt 已安装, 版本', m.__dict__.get('__version__','?'))" 2>&1 | head -2

echo ""
echo "=== apt 里的候选包 ==="
apt-cache policy python3-paho-mqtt 2>/dev/null | head -3
echo "---"
apt-cache policy mosquitto mosquitto-clients 2>/dev/null | head -6

echo ""
echo "=== 当前监听端口 ==="
ss -lnt 2>/dev/null | grep -E ':1883|:8000' || echo "  1883/8000 均空闲"

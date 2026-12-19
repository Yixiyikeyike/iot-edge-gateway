#!/bin/bash
#
# 让 mosquitto 监听 0.0.0.0，这样 QEMU 里的网关（10.0.2.15）
# 才能通过宿主机地址 10.0.2.2 连上 broker。
#
# 说明：mosquitto 2.x 在没有任何 listener 配置时只监听 127.0.0.1。
#       我们显式声明 listener 1883 0.0.0.0，就会替换掉那个隐式的本地监听。

CONF=/etc/mosquitto/conf.d/lan.conf

echo "=== 1. 写入配置 $CONF ==="
cat > "$CONF" <<'EOF'
# 允许局域网（含 QEMU 虚拟机）访问
listener 1883 0.0.0.0
allow_anonymous true
EOF
cat "$CONF"

echo ""
echo "=== 2. 重启 mosquitto ==="
systemctl restart mosquitto
sleep 1
systemctl is-active mosquitto

echo ""
echo "=== 3. 监听状态（应为 0.0.0.0:1883）==="
ss -lnt | grep 1883

#!/bin/bash
echo "=== 1. 当前进程 ==="
pgrep -af 'server.main' || echo "  服务器未运行"
pgrep -af mosquitto | head -2 || echo "  mosquitto 未运行"

echo ""
echo "=== 2. 端口 ==="
ss -lnt 2>/dev/null | grep -E ':8000|:1883' || echo "  8000/1883 都未监听"

echo ""
echo "=== 3. 启动 mosquitto（如果没跑）==="
if ! pgrep -x mosquitto >/dev/null; then
    mkdir -p /var/lib/mosquitto /var/log
    cat > /tmp/mosq.conf <<'EOF'
listener 1883 0.0.0.0
allow_anonymous true
EOF
    mosquitto -c /tmp/mosq.conf -d
    sleep 1
    echo "  已启动"
else
    echo "  已在运行"
fi

echo ""
echo "=== 4. 启动服务器（如果没跑）==="
if ! pgrep -f 'server.main' >/dev/null; then
    cd /home/dev/server || exit 1
    nohup ./run.sh > /tmp/server.log 2>&1 &
    sleep 3
    echo "  已启动"
else
    echo "  已在运行"
fi

echo ""
echo "=== 5. 验证 ==="
ss -lnt 2>/dev/null | grep -E ':8000|:1883'
curl -s http://127.0.0.1:8000/api/health; echo

echo ""
echo "=== 6. 起一个模拟网关（让界面有数据）==="
if ! pgrep -f fake_gateway >/dev/null; then
    cd /home/dev/server || exit 1
    nohup python3 -u test/fake_gateway.py --interval 1 > /tmp/fakegw.log 2>&1 &
    sleep 3
    echo "  已启动模拟网关"
else
    echo "  模拟网关已在运行"
fi

echo ""
sleep 2
curl -s http://127.0.0.1:8000/api/status; echo

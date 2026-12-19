#!/bin/bash
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
WSRC="$(cd "$HERE/.." && pwd)"
DST=/home/dev/server

echo "=== 1. 同步服务器代码 ==="
cp -r "$WSRC"/. "$DST"/

echo "=== 2. 确保 broker 在跑 ==="
if ! ss -lnt 2>/dev/null | grep -q ':1883'; then
    cat > /tmp/mosq.conf <<'EOF'
listener 1883 0.0.0.0
allow_anonymous true
EOF
    mosquitto -c /tmp/mosq.conf -d
    sleep 1
fi
ss -lnt | grep 1883

echo ""
echo "=== 3. 重启服务器 ==="
pkill -f 'python3 -m server.main' 2>/dev/null
sleep 1
cd "$DST" || exit 1
nohup ./run.sh > /tmp/server.log 2>&1 &
sleep 3
tail -6 /tmp/server.log

echo ""
echo "=== 4. 启动 3 个模拟设备 ==="
pkill -f fake_gateway 2>/dev/null
sleep 1
nohup python3 -u test/fake_gateway.py --device stm32-01 --interval 2 > /tmp/gw1.log 2>&1 &
nohup python3 -u test/fake_gateway.py --device stm32-02 --high --interval 2 > /tmp/gw2.log 2>&1 &
nohup python3 -u test/fake_gateway.py --device esp32-03 --base-temp 18 --base-humi 45 --interval 2 > /tmp/gw3.log 2>&1 &
sleep 7

echo ""
echo "=== 5. 设备列表 GET /api/devices ==="
curl -s http://127.0.0.1:8000/api/devices | python3 -m json.tool

echo ""
echo "=== 6. 完整状态（只看 gateway 和 devices 概要）==="
curl -s http://127.0.0.1:8000/api/status | python3 -c "
import json,sys
d=json.load(sys.stdin)
print('gateway:', json.dumps(d['gateway'], ensure_ascii=False))
print('devices:')
for x in d['devices']:
    print('  %-10s online=%-5s temp=%-6s humi=%-6s alarm=%s' % (x['id'], x['online'], x['temp'], x['humi'], x['alarm_active']))
print('actuators:', d['actuators'])
print('stats:', d['stats'])
"

echo ""
echo "=== 7. 按设备查历史（stm32-02）==="
curl -s "http://127.0.0.1:8000/api/history?device=stm32-02&limit=3" | python3 -m json.tool

echo ""
echo "=== 8. 指定设备最新值（esp32-03）==="
curl -s "http://127.0.0.1:8000/api/latest?device=esp32-03" | python3 -m json.tool

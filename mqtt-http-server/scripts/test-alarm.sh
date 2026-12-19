#!/bin/bash
echo "=== 1. 切换到高温模式，触发告警 ==="
pkill -f fake_gateway 2>/dev/null
sleep 1
cd /home/dev/server || exit 1
nohup python3 -u test/fake_gateway.py --high --interval 1 > /tmp/fakegw2.log 2>&1 &
sleep 5

echo "--- 模拟网关输出 ---"
tail -5 /tmp/fakegw2.log

echo ""
echo "=== 2. 告警接口 ==="
curl -s 'http://127.0.0.1:8000/api/alarms?limit=3'; echo

echo ""
echo "=== 3. 状态里的告警字段 ==="
curl -s http://127.0.0.1:8000/api/status | python3 -c "import json,sys; d=json.load(sys.stdin); print(json.dumps({'alarm':d['alarm'],'sensors':d['sensors']}, ensure_ascii=False, indent=2))"

echo ""
echo "=== 4. 服务器日志尾部 ==="
tail -8 /tmp/server.log

echo ""
echo "=== 5. 恢复常温模式 ==="
pkill -f fake_gateway 2>/dev/null
sleep 1
nohup python3 -u test/fake_gateway.py --interval 1 > /tmp/fakegw.log 2>&1 &
sleep 2
echo "  已恢复"

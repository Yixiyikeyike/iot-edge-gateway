#!/bin/bash
# 把模拟网关切成高温模式，验证上位机的"高温自动响喇叭"规则
pkill -f fake_gateway 2>/dev/null
sleep 1

cd /home/dev/server || exit 1
nohup python3 -u test/fake_gateway.py --high --interval 1 > /tmp/fakegw_high.log 2>&1 &
sleep 4

echo "=== 模拟网关（高温）==="
tail -3 /tmp/fakegw_high.log

echo ""
echo "=== 服务器状态（应看到 temp 45 左右，且 buzzer=1）==="
curl -s http://127.0.0.1:8000/api/status; echo

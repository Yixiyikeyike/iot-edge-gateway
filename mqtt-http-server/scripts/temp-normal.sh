#!/bin/bash
# 切回常温，让界面处于正常状态
pkill -f fake_gateway 2>/dev/null
sleep 2
cd /home/dev/server || exit 1
nohup python3 -u test/fake_gateway.py --interval 1 > /root/gw_normal.log 2>&1 &
sleep 5

echo "=== 服务器状态 ==="
curl -s http://127.0.0.1:8000/api/status; echo

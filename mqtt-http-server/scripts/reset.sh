#!/bin/bash
echo "=== 1. 停止服务器 ==="
pkill -f 'server.main' 2>/dev/null
sleep 1

echo "=== 2. 清空数据库（重新开始计数）==="
rm -f /home/dev/server/data/server.db /home/dev/server/data/server.db-wal /home/dev/server/data/server.db-shm
ls /home/dev/server/data/ 2>/dev/null || echo "  data 目录为空"

echo "=== 3. 重新启动服务器 ==="
cd /home/dev/server || exit 1
nohup ./run.sh > /tmp/server.log 2>&1 &
sleep 3
pgrep -af 'server.main' | head -1
curl -s http://127.0.0.1:8000/api/health; echo
sleep 1
curl -s http://127.0.0.1:8000/api/status; echo

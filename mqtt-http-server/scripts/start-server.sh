#!/bin/bash
# 注意：不要用 pgrep -f 'server.main'，会误匹配 VS Code 的 server-main.js
if ! ss -lnt 2>/dev/null | grep -q ':8000'; then
    echo "=== 启动服务器 ==="
    cd /home/dev/server || exit 1
    nohup ./run.sh > /tmp/server.log 2>&1 &
    sleep 3
else
    echo "=== 服务器已在运行 ==="
fi

echo ""
echo "=== 端口监听 ==="
ss -lnt 2>/dev/null | grep -E ':8000|:1883'

echo ""
echo "=== 健康检查 ==="
curl -s --max-time 3 http://127.0.0.1:8000/api/health; echo

echo ""
echo "=== 当前状态 ==="
curl -s --max-time 3 http://127.0.0.1:8000/api/status; echo

echo ""
echo "=== 进程 ==="
ps aux | grep -E 'python3 -m server\.main|fake_gateway' | grep -v grep | awk '{print "  " $2, $11, $12, $13, $14}'

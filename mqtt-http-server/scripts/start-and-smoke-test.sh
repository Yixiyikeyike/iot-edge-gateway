#!/bin/bash
set -u
# 源码目录 = 本脚本所在目录的上一级（mqtt-http-server/）
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SRC="$(cd "$HERE/.." && pwd)"
DST=/home/dev/server

echo "=== 1. 拷贝项目到 WSL ==="
rm -rf "$DST"
mkdir -p "$DST"
cp -r "$SRC"/. "$DST"/
chmod +x "$DST/run.sh" "$DST/test/api_test.sh"
find "$DST" -maxdepth 2 -type f | sed "s|$DST/|  |" | sort

echo ""
echo "=== 2. 启动服务器 ==="
pkill -f 'server.main' 2>/dev/null
sleep 1
cd "$DST" || exit 1
nohup ./run.sh > /tmp/server.log 2>&1 &
sleep 3
echo "  进程: $(pgrep -af 'server.main' | head -1)"
echo "  --- 启动日志 ---"
head -12 /tmp/server.log

echo ""
echo "=== 3. 健康检查 ==="
curl -s http://127.0.0.1:8000/api/health; echo

echo ""
echo "=== 4. 启动模拟网关（每秒一条遥测）==="
pkill -f fake_gateway 2>/dev/null
sleep 1
nohup python3 "$DST/test/fake_gateway.py" --interval 1 > /tmp/fakegw.log 2>&1 &
sleep 5
tail -4 /tmp/fakegw.log

echo ""
echo "=== 5. 服务器状态（应有温湿度、网关在线）==="
curl -s http://127.0.0.1:8000/api/status; echo

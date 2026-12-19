#!/bin/bash
#
# start-stress-1h.sh —— 1 小时稳定性压测：120 台设备 × 1 条/秒
#
# 输出：
#   /tmp/stress_1h.log          压测发布器日志
#   /tmp/stress_1h_sent.json    结束时的发送统计
#   /tmp/stress_1h_monitor.csv  每 30 秒采样的资源数据
#
set -u

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

cd /home/dev/server || exit 1

rm -f /tmp/stress_1h_sent.json /tmp/stress_1h.log /tmp/stress_1h_monitor.csv

nohup python3 -u test/stress_devices.py \
    --devices 120 --rate 1 --duration 3600 \
    --sent-file /tmp/stress_1h_sent.json \
    > /tmp/stress_1h.log 2>&1 &
echo $! > /tmp/stress_1h.pid

nohup bash "$HERE/stress-monitor.sh" 3800 30 \
    > /tmp/stress_1h_monitor.csv 2>&1 &
echo $! > /tmp/stress_1h_mon.pid

sleep 35
echo "=== 压测发布器 ==="
tail -3 /tmp/stress_1h.log
echo ""
echo "=== 监控采样（前 3 行）==="
head -3 /tmp/stress_1h_monitor.csv
echo ""
echo "=== PID ==="
echo "  stress=$(cat /tmp/stress_1h.pid)  monitor=$(cat /tmp/stress_1h_mon.pid)"

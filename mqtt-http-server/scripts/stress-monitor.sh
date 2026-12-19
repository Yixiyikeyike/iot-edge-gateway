#!/bin/bash
# stress-monitor.sh —— 采样网关/服务器/QEMU 的资源，输出 CSV
# 用法: stress-monitor.sh [采样秒数] [间隔秒]
DUR=${1:-3700}
INTERVAL=${2:-30}
END=$(( $(date +%s) + DUR ))

echo "ts,gw_rss_kb,gw_rx,gw_drops,gw_queue,gw_devices,qemu_rss_mb,qemu_cpu,srv_rss_mb"

while [ "$(date +%s)" -lt "$END" ]; do
    TS=$(date +%s)
    GW=$(curl -s --max-time 3 http://127.0.0.1:18080/ | python3 -c "
import json,sys
try:
    d=json.load(sys.stdin)
    print('%s,%s,%s,%s,%s' % (d.get('rss_kb'),d.get('rx_total'),d.get('queue_drops'),d.get('queue'),d.get('device_count')))
except Exception:
    print('-,-,-,-,-')
" 2>/dev/null)

    # QEMU 进程：comm 精确匹配 qemu-system-arm
    QEMU=$(ps -eo comm=,rss=,pcpu= | awk '$1=="qemu-system-arm"{print $2,$3; exit}')
    QMB=$(( ${QEMU%% *} / 1024 ))
    QCPU=${QEMU##* }

    # 服务器进程
    SPID=$(pgrep -f 'python3 -m server.main' | head -1)
    if [ -n "$SPID" ]; then
        SMB=$(( $(ps -o rss= -p "$SPID" | tr -d ' ') / 1024 ))
    else
        SMB=-1
    fi

    echo "${TS},${GW},${QMB},${QCPU},${SMB}"
    sleep "$INTERVAL"
done

#!/bin/bash
# 单次压测：参数 N(设备数) RATE(每设备每秒条数) DUR(秒) HOT(超温比例)
N=${1:-32}
RATE=${2:-1}
DUR=${3:-60}
HOT=${4:-0}

GW=http://127.0.0.1:18080/
SRV=http://127.0.0.1:8000/api/status
OUT=/tmp/stress_sent.json
rm -f "$OUT"

# 基线
G0=$(curl -s --max-time 5 "$GW" | python3 -c "import sys,json;d=json.load(sys.stdin);print(d['rx_total'],d['queue_drops'],d['rss_kb'],d['device_count'])")
S0=$(curl -s --max-time 5 "$SRV" | python3 -c "import sys,json;d=json.load(sys.stdin);print(d['stats']['telemetry_total'])")

echo "=== 压测: 设备=$N 速率=$RATE/s 总速率≈$(( N*RATE ))条/s 持续=${DUR}s 超温比例=$HOT ==="
echo "  基线: 网关(rx,drops,rss_kb,devices)=$G0  服务器(telemetry_total)=$S0"

T0=$(date +%s)
python3 -u /home/dev/server/test/stress_devices.py \
  --devices "$N" --rate "$RATE" --duration "$DUR" --hot "$HOT" --sent-file "$OUT" 2>&1 | tail -2
T1=$(date +%s)

# 等队列消化
sleep 6

G1=$(curl -s --max-time 5 "$GW" | python3 -c "import sys,json;d=json.load(sys.stdin);print(d['rx_total'],d['queue_drops'],d['rss_kb'],d['device_count'])")
S1=$(curl -s --max-time 5 "$SRV" | python3 -c "import sys,json;d=json.load(sys.stdin);print(d['stats']['telemetry_total'])")

QEMU=$(ps -eo comm=,pcpu=,rss= | awk '$1=="qemu-system-arm"{print $2, $3; exit}')

python3 - "$G0" "$G1" "$S0" "$S1" "$OUT" "$T0" "$T1" "$QEMU" <<'PY'
import json, sys

g0 = list(map(int, sys.argv[1].split()))
g1 = list(map(int, sys.argv[2].split()))
s0 = int(sys.argv[3]); s1 = int(sys.argv[4])
sent = json.load(open(sys.argv[5])) if sys.argv[5] else {}
dur = int(sys.argv[7]) - int(sys.argv[6])
q = sys.argv[8].split()

rx_delta = g1[0] - g0[0]
drops_delta = g1[1] - g0[1]
srv_delta = s1 - s0
n_sent = sent.get("sent", 0)
gw_loss = (n_sent - rx_delta) / n_sent * 100 if n_sent else 0
srv_loss = (n_sent - srv_delta) / n_sent * 100 if n_sent else 0
print(f"  实际: 发送={n_sent} 网关收到={rx_delta} 服务器收到={srv_delta} 耗时={dur}s")
print(f"  到达率: 网关 {100-gw_loss:.2f}%  服务器 {100-srv_loss:.2f}%  (丢失 网关 {gw_loss:.2f}% / 服务器 {srv_loss:.2f}%)")
print(f"  队列丢弃增量={drops_delta}  网关RSS {g0[2]}KB -> {g1[2]}KB  设备数 {g0[3]} -> {g1[3]}")
if q and len(q) >= 2:
    print(f"  QEMU CPU={q[0]}%  RSS={int(q[1])//1024}MB")
PY

#!/bin/bash
#
# run-stress-gateway.sh —— 压测专用：启动网关（不启模拟设备，关闭本地采集）
#
# 与 run-demo.sh 的区别：
#   1. 不启动 sensor_sim（所有设备都由外部的 stress_devices.py 模拟）
#   2. 关闭网关本地采集（sample_interval_ms 调成 1 小时），避免 local-sim 干扰计数
#   3. 把网关 8080 状态服务映射到宿主机 18080，方便宿主机查看 rx_total/queue_drops/rss_kb
#
# 用法：
#   bash scripts/host/run-stress-gateway.sh
#   然后从宿主机：curl http://127.0.0.1:18080/

IMG=/home/dev/buildroot-lab/vexpress-a9/images
LOG=/tmp/gw-stress.log

{
  sleep 18
  echo root
  sleep 2

  # 关闭本地采集（避免 local-sim 混进压测统计）
  echo 'sed -i "s/^sample_interval_ms.*/sample_interval_ms = 3600000/" /etc/gateway.conf'
  echo 'kill -HUP $(cat /var/run/gateway.pid)'
  echo 'echo "stress gateway ready"'
  echo 'sleep 7200'
} | timeout 7400 qemu-system-arm \
  -M vexpress-a9 -smp 1 -m 512M \
  -kernel "$IMG/zImage" -dtb "$IMG/vexpress-v2p-ca9.dtb" \
  -drive file="$IMG/rootfs.ext2",if=sd,format=raw \
  -append "console=ttyAMA0,115200 rootwait root=/dev/mmcblk0 rw" \
  -net nic,model=lan9118 -net user,hostfwd=tcp::18080-:8080 \
  -nographic -no-reboot > "$LOG" 2>&1

echo "QEMU 退出码=$?"

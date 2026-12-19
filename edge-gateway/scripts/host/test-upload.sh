#!/bin/bash
IMG=/home/dev/buildroot-lab/vexpress-a9/images
LOG=/tmp/fwd-test.log

{
  sleep 18
  echo root
  sleep 2
  echo 'echo "===1 启动 broker ==="'
  echo 'mosquitto -d 2>/dev/null; sleep 2; netstat -lnt | grep 1883'
  echo 'echo "===2 订阅 gw/telemetry（模拟 Win11 服务器）==="'
  echo 'mosquitto_sub -t gw/telemetry -C 3 -W 20 > /tmp/fwd.log 2>&1 &'
  echo 'sleep 1'
  echo 'echo "===3 模拟设备上报 3 条 ==="'
  echo 'sensor_sim -i 1 > /tmp/s.log 2>&1 & sleep 4'
  echo 'echo "===4 网关转发收到的内容 ==="'
  echo 'cat /tmp/fwd.log'
  echo 'echo "===5 网关日志里的转发记录 ==="'
  echo 'grep "收到上报" /var/log/gateway.log | tail -3'
  sleep 2
  echo poweroff
} | timeout 100 qemu-system-arm \
  -M vexpress-a9 -smp 1 -m 512M \
  -kernel "$IMG/zImage" -dtb "$IMG/vexpress-v2p-ca9.dtb" \
  -drive file="$IMG/rootfs.ext2",if=sd,format=raw \
  -append "console=ttyAMA0,115200 rootwait root=/dev/mmcblk0 rw" \
  -net nic,model=lan9118 -net user \
  -nographic -no-reboot > "$LOG" 2>&1

sed -E 's/\x1B\[[0-9;]*[mK]//g; s/\r//g' "$LOG" | sed -n '/===1 启动 broker ===/,$p' | head -40

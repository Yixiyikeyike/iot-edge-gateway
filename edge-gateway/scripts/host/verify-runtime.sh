#!/bin/bash
IMG=/home/dev/buildroot-lab/vexpress-a9/images
LOG=/tmp/final-check.log

{
  sleep 20
  echo root
  sleep 2
  echo 'echo "===A 开机自启情况==="'
  echo 'ls -l /var/run/gateway.pid 2>/dev/null; cat /var/run/gateway.pid 2>/dev/null; echo; ps | grep -v grep | grep gateway'
  echo 'echo "===B 重复启动（应提示 already running）==="'
  echo '/etc/init.d/S99gateway start'
  echo 'echo "===C 启动 broker + 模拟上报==="'
  echo 'mosquitto -d 2>/dev/null; sleep 1; sensor_sim -i 1 > /tmp/s.log 2>&1 & sleep 5; tail -2 /tmp/s.log'
  echo 'sleep 2; echo -n "数据库记录数: "; sqlite3 /data/gateway.db "SELECT COUNT(*) FROM telemetry;"'
  echo 'echo "===D 状态服务==="'
  echo 'wget -qO- http://127.0.0.1:8080/ | head -c 300; echo'
  echo 'echo "===E 停止（应 OK 且无残留）==="'
  echo '/etc/init.d/S99gateway stop'
  echo 'sleep 2; ps | grep -v grep | grep -c gateway'
  echo 'echo "===F 日志尾部==="'
  echo 'tail -6 /var/log/gateway.log'
  sleep 3
  echo poweroff
} | timeout 110 qemu-system-arm \
  -M vexpress-a9 -smp 1 -m 512M \
  -kernel "$IMG/zImage" -dtb "$IMG/vexpress-v2p-ca9.dtb" \
  -drive file="$IMG/rootfs.ext2",if=sd,format=raw \
  -append "console=ttyAMA0,115200 rootwait root=/dev/mmcblk0 rw" \
  -net nic,model=lan9118 -net user \
  -nographic -no-reboot > "$LOG" 2>&1

echo "退出码=$?"
sed -E 's/\x1B\[[0-9;]*[mK]//g; s/\r//g' "$LOG" | sed -n '/===A 开机自启情况===/,$p' | head -55

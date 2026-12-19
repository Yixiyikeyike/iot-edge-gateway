#!/bin/bash
IMG=/home/dev/buildroot-lab/vexpress-a9/images
LOG=/tmp/multidev-gw.log

{
  sleep 18
  echo root
  sleep 2

  echo 'echo "===1 网关进程与配置 ==="'
  echo 'ps | grep -v grep | grep gateway'
  echo 'grep broker_uri /etc/gateway.conf'

  echo 'echo "===2 启动 3 个模拟 MCU ==="'
  echo 'sensor_sim -H 10.0.2.2 -d stm32-01 -i 2 > /tmp/s1.log 2>&1 &'
  echo 'sensor_sim -H 10.0.2.2 -d stm32-02 -t 45 -i 2 > /tmp/s2.log 2>&1 &'
  echo 'sensor_sim -H 10.0.2.2 -d esp32-03 -t 18 -u 45 -i 2 > /tmp/s3.log 2>&1 &'
  echo 'sleep 10'

  echo 'echo "===3 网关自身状态服务（设备列表）==="'
  echo 'wget -qO- http://127.0.0.1:8080/ | head -c 1500; echo'

  echo 'echo "===4 网关数据库按设备统计 ==="'
  echo 'sqlite3 /data/gateway.db "SELECT device, COUNT(*) FROM telemetry GROUP BY device;"'

  echo 'echo "===5 网关日志（新设备接入 / 收到上报 / 告警）==="'
  echo 'grep -E "新设备接入|收到上报|告警" /var/log/gateway.log | tail -10'

  sleep 2
  echo poweroff
} | timeout 130 qemu-system-arm \
  -M vexpress-a9 -smp 1 -m 512M \
  -kernel "$IMG/zImage" -dtb "$IMG/vexpress-v2p-ca9.dtb" \
  -drive file="$IMG/rootfs.ext2",if=sd,format=raw \
  -append "console=ttyAMA0,115200 rootwait root=/dev/mmcblk0 rw" \
  -net nic,model=lan9118 -net user \
  -nographic -no-reboot > "$LOG" 2>&1

echo "QEMU 退出码=$?"
sed -E 's/\x1B\[[0-9;]*[mK]//g; s/\r//g' "$LOG" | sed -n '/===1 网关进程与配置===/,$p' | head -60

#!/bin/bash
#
# 后台运行 QEMU 网关，给宿主机留出时间下发 HTTP 控制指令。
# 结果写到 /tmp/integration2.log

IMG=/home/dev/buildroot-lab/vexpress-a9/images
LOG=/tmp/integration2.log

{
  sleep 18
  echo root
  sleep 2
  echo 'echo "===G1 网关指向宿主机 broker ==="'
  echo 'sed -i "s|^broker_uri.*|broker_uri = tcp://10.0.2.2:1883|" /etc/gateway.conf'
  echo '/etc/init.d/S99gateway restart'
  echo 'sleep 3'
  echo 'sensor_sim -H 10.0.2.2 -i 1 > /tmp/sim.log 2>&1 &'
  echo 'echo "===G2 网关已就绪，等待宿主机下发指令（45 秒）==="'
  echo 'sleep 45'
  echo 'echo "===G3 网关执行器最终状态 ==="'
  echo 'cat /tmp/actuator_state.json; echo'
  echo 'echo "===G4 网关日志（应有执行指令记录）==="'
  echo 'grep -E "执行指令|收到上报" /var/log/gateway.log | tail -6'
  echo 'echo "===G5 服务器指令记录 ==="'
  echo 'wget -qO- "http://10.0.2.2:8000/api/commands?limit=3"; echo'
  echo 'echo "===G6 服务器状态 ==="'
  echo 'wget -qO- "http://10.0.2.2:8000/api/latest"; echo'
  sleep 3
  echo poweroff
} | timeout 130 qemu-system-arm \
  -M vexpress-a9 -smp 1 -m 512M \
  -kernel "$IMG/zImage" -dtb "$IMG/vexpress-v2p-ca9.dtb" \
  -drive file="$IMG/rootfs.ext2",if=sd,format=raw \
  -append "console=ttyAMA0,115200 rootwait root=/dev/mmcblk0 rw" \
  -net nic,model=lan9118 -net user \
  -nographic -no-reboot > "$LOG" 2>&1

echo "QEMU 退出码=$?"
sed -E 's/\x1B\[[0-9;]*[mK]//g; s/\r//g' "$LOG" | sed -n '/===G1/,$p'

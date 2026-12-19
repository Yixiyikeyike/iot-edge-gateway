#!/bin/bash
#
# 真实网关 -> 宿主机 broker -> 服务器 的端到端联调
#
# 网络关系：
#   QEMU 客户机（网关 10.0.2.15） --QEMU user NAT--> 宿主机（10.0.2.2）
#   宿主机上 mosquitto 监听 0.0.0.0:1883，服务器 HTTP 监听 0.0.0.0:8000
#
# 因此要把网关的 broker 地址从 127.0.0.1 改成 10.0.2.2（宿主机在 NAT 里的地址）

IMG=/home/dev/buildroot-lab/vexpress-a9/images
LOG=/tmp/integration.log

{
  sleep 18
  echo root
  sleep 2

  echo 'echo "===1 把网关指向宿主机 broker ==="'
  echo 'sed -i "s|^broker_uri.*|broker_uri = tcp://10.0.2.2:1883|" /etc/gateway.conf'
  echo 'grep broker_uri /etc/gateway.conf'

  echo 'echo "===2 重启网关 ==="'
  echo '/etc/init.d/S99gateway restart'
  echo 'sleep 4'

  echo 'echo "===3 模拟设备上报到宿主机 broker ==="'
  echo 'sensor_sim -H 10.0.2.2 -i 1 > /tmp/sim.log 2>&1 &'
  echo 'sleep 8'
  echo 'tail -2 /tmp/sim.log'

  echo 'echo "===4 从虚拟机上访问服务器（验证网关侧能看到服务器）==="'
  echo 'wget -qO- http://10.0.2.2:8000/api/status | head -c 400; echo'

  echo 'echo "===5 模拟上位机下发指令：舵机 120 度 ==="'
  echo 'mosquitto_pub -h 10.0.2.2 -t cmd/actuator -m "{\"device\":\"servo\",\"value\":120}"'
  echo 'sleep 2'
  echo 'echo -n "  网关执行器状态: "; cat /tmp/actuator_state.json; echo'

  echo 'echo "===6 服务器上的指令记录（应看到 result=ok）==="'
  echo 'wget -qO- "http://10.0.2.2:8000/api/commands?limit=3"; echo'

  echo 'echo "===7 网关日志尾部 ==="'
  echo 'tail -6 /var/log/gateway.log'

  sleep 3
  echo poweroff
} | timeout 130 qemu-system-arm \
  -M vexpress-a9 -smp 1 -m 512M \
  -kernel "$IMG/zImage" -dtb "$IMG/vexpress-v2p-ca9.dtb" \
  -drive file="$IMG/rootfs.ext2",if=sd,format=raw \
  -append "console=ttyAMA0,115200 rootwait root=/dev/mmcblk0 rw" \
  -net nic,model=lan9118 -net user \
  -nographic -no-reboot > "$LOG" 2>&1

echo "退出码=$?"
sed -E 's/\x1B\[[0-9;]*[mK]//g; s/\r//g' "$LOG" | sed -n '/===1 把网关指向宿主机 broker ===/,$p' | head -60

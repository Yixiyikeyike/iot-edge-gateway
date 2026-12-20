#!/bin/bash
#
# run-demo-a15.sh —— vexpress-a15 移植验证：启动网关 + 3 个模拟 MCU
#
# 与 run-demo.sh 的唯一区别是板级参数：
#   -M vexpress-a15 -cpu cortex-a15 -m 1024M
#   -dtb vexpress-v2p-ca15-tc1.dtb
# 其余内核、rootfs、网关程序、MQTT 参数完全复用。
#
# 用法：
#   bash edge-gateway/scripts/host/run-demo-a15.sh
#   后台：nohup bash edge-gateway/scripts/host/run-demo-a15.sh > /tmp/gw-a15-run.log 2>&1 &

IMG=/home/dev/buildroot-lab/vexpress-a15/images
LOG=/tmp/gw-a15-demo.log

if [ ! -f "$IMG/vexpress-v2p-ca15-tc1.dtb" ]; then
    echo "找不到 dtb：$IMG/vexpress-v2p-ca15-tc1.dtb" >&2
    exit 1
fi

echo "启动 vexpress-a15 网关（日志：$LOG），Ctrl+C 可结束"

{
  sleep 22
  echo root
  sleep 2

  echo 'sensor_sim -H 10.0.2.2 -d stm32-01 -i 2 > /tmp/s1.log 2>&1 &'
  echo 'sensor_sim -H 10.0.2.2 -d stm32-02 -t 45 -i 2 > /tmp/s2.log 2>&1 &'
  echo 'sensor_sim -H 10.0.2.2 -d esp32-03 -t 18 -u 45 -i 2 > /tmp/s3.log 2>&1 &'
  echo 'echo "a15 gateway + 3 devices ready"'

  echo 'sleep 86400'
} | timeout 86500 qemu-system-arm \
  -M vexpress-a15 -cpu cortex-a15 -smp 2 -m 1024M \
  -kernel "$IMG/zImage" -dtb "$IMG/vexpress-v2p-ca15-tc1.dtb" \
  -drive file="$IMG/rootfs.ext2",if=sd,format=raw \
  -append "console=ttyAMA0,115200 rootwait root=/dev/mmcblk0 rw" \
  -net nic,model=lan9118 -net user,hostfwd=tcp::18080-:8080 \
  -nographic -no-reboot > "$LOG" 2>&1

echo "QEMU 退出码=$?"

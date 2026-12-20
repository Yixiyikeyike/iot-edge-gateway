#!/bin/bash
#
# run-demo.sh —— 一键启动演示环境（网关 + 3 个模拟 MCU）
#
# 做三件事：
#   1. 启动 QEMU 里的 ARM Linux 网关（镜像已含多设备版程序，开机自启）
#   2. 在虚拟机里启动 3 个模拟设备：stm32-01（常温）、stm32-02（高温）、esp32-03（低温）
#   3. 把网关 8080 状态服务映射到宿主机 18080：curl http://127.0.0.1:18080/
#   4. 常驻运行（默认 24 小时），Ctrl+C 可提前结束
#
# 前提：
#   - 宿主机 mosquitto 已在 0.0.0.0:1883 监听（见 mqtt-http-server/deploy/mosquitto-lan.conf）
#   - 服务器已启动（cd ~/server && ./run.sh）
#
# 用法：
#   bash scripts/host/run-demo.sh
#   或者后台跑：nohup bash scripts/host/run-demo.sh > /tmp/gw-demo.log 2>&1 &

IMG=/home/dev/buildroot-lab/vexpress-a9/images
LOG=/tmp/gw-demo.log

if [ ! -f "$IMG/zImage" ]; then
    echo "找不到镜像：$IMG/zImage" >&2
    exit 1
fi

echo "启动网关（日志：$LOG），Ctrl+C 可结束"

{
  sleep 18
  echo root
  sleep 2

  # 3 个模拟设备：client_id 会因为设备名不同而唯一，不会互相顶掉
  echo 'sensor_sim -H 10.0.2.2 -d stm32-01 -i 2 > /tmp/s1.log 2>&1 &'
  echo 'sensor_sim -H 10.0.2.2 -d stm32-02 -t 45 -i 2 > /tmp/s2.log 2>&1 &'
  echo 'sensor_sim -H 10.0.2.2 -d esp32-03 -t 18 -u 45 -i 2 > /tmp/s3.log 2>&1 &'
  echo 'echo "gateway + 3 devices ready"'

  # 常驻 24 小时（不想等就 Ctrl+C，或 pkill -f qemu-system-arm）
  echo 'sleep 86400'
} | timeout 86500 qemu-system-arm \
  -M vexpress-a9 -smp 1 -m 512M \
  -kernel "$IMG/zImage" -dtb "$IMG/vexpress-v2p-ca9.dtb" \
  -drive file="$IMG/rootfs.ext2",if=sd,format=raw \
  -append "console=ttyAMA0,115200 rootwait root=/dev/mmcblk0 rw" \
  -net nic,model=lan9118 -net user,hostfwd=tcp::18080-:8080 \
  -nographic -no-reboot > "$LOG" 2>&1

echo "QEMU 退出码=$?"

#!/bin/bash
OUT=/home/dev/buildroot-lab/vexpress-a9
IMG=$OUT/images
LOG=/tmp/vexpress-shell.log

# 用管道喂命令：等启动完，root 登录，然后执行检查项，最后关机
{
  sleep 22
  echo root
  sleep 2
  echo 'echo "===== 系统 ====="'
  echo uname -a
  echo 'cat /etc/os-release | head -2'
  echo 'echo "===== CPU/内存 ====="'
  echo 'grep -c processor /proc/cpuinfo; free -m | head -2'
  echo 'echo "===== 网络 ====="'
  echo 'ip -4 addr show | grep -E "inet |^[0-9]"'
  echo 'ping -c 2 -W 2 10.0.2.2 2>&1 | tail -3'
  echo 'echo "===== GPIO（点灯要用的） ====="'
  echo 'ls /sys/class/gpio 2>&1'
  echo 'cat /proc/interrupts | head -5'
  echo 'echo "===== 设备节点 ====="'
  echo 'ls /dev | head -20'
  echo 'echo "===== SPI/I2C 控制器 ====="'
  echo 'ls /sys/class/spi_master /sys/class/i2c-adapter 2>&1'
  sleep 3
  echo poweroff
} | timeout 75 qemu-system-arm \
  -M vexpress-a9 -smp 1 -m 512M \
  -kernel "$IMG/zImage" \
  -dtb "$IMG/vexpress-v2p-ca9.dtb" \
  -drive file="$IMG/rootfs.ext2",if=sd,format=raw \
  -append "console=ttyAMA0,115200 rootwait root=/dev/mmcblk0 rw" \
  -net nic,model=lan9118 -net user \
  -nographic -no-reboot > "$LOG" 2>&1

echo "=== 命令输出（过滤内核日志，只看 shell 结果） ==="
sed -E 's/\x1B\[[0-9;]*[mK]//g; s/\r//g' "$LOG" \
  | sed -n '/===== 系统 =====/,$p' | head -60

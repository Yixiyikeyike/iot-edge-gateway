#!/bin/bash
IMG=/home/dev/buildroot-lab/vexpress-a9/images
LOG=/tmp/gpio-led2.log

{
  sleep 22
  echo root
  sleep 2
  echo 'echo "=== 1. sysfs GPIO 控制器 ==="'
  echo 'for c in /sys/class/gpio/gpiochip*; do echo "$c base=$(cat $c/base) ngpio=$(cat $c/ngpio) label=$(cat $c/label)"; done'
  echo 'echo "=== 2. 传统点灯：export 512 ==="'
  echo 'echo 512 > /sys/class/gpio/export && echo "export OK"'
  echo 'sleep 1; ls /sys/class/gpio/gpio512/'
  echo 'echo out > /sys/class/gpio/gpio512/direction && echo "direction = $(cat /sys/class/gpio/gpio512/direction)"'
  echo 'echo 1 > /sys/class/gpio/gpio512/value; echo "写1 -> 读回 $(cat /sys/class/gpio/gpio512/value)  （灯亮）"'
  echo 'echo 0 > /sys/class/gpio/gpio512/value; echo "写0 -> 读回 $(cat /sys/class/gpio/gpio512/value)  （灯灭）"'
  echo 'echo "=== 3. libgpiod 方式 ==="'
  echo 'gpioset gpiochip0 0=1 && echo "gpioset 成功"'
  echo 'gpioget gpiochip0 0'
  echo 'echo "=== 4. 清理 ==="'
  echo 'echo 512 > /sys/class/gpio/unexport && echo "unexport OK"'
  sleep 3
  echo poweroff
} | timeout 80 qemu-system-arm \
  -M vexpress-a9 -smp 1 -m 512M \
  -kernel "$IMG/zImage" -dtb "$IMG/vexpress-v2p-ca9.dtb" \
  -drive file="$IMG/rootfs.ext2",if=sd,format=raw \
  -append "console=ttyAMA0,115200 rootwait root=/dev/mmcblk0 rw" \
  -net nic,model=lan9118 -net user \
  -nographic -no-reboot > "$LOG" 2>&1

sed -E 's/\x1B\[[0-9;]*[mK]//g; s/\r//g' "$LOG" | sed -n '/=== 1. sysfs GPIO/,$p' | head -45

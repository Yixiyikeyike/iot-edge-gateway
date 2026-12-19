#!/bin/bash
IMG=/home/dev/buildroot-lab/vexpress-a9/images
LOG=/tmp/gw-e2e.log

{
  sleep 20
  echo root
  sleep 2
  echo 'chmod +x /usr/bin/gw_test.sh; /usr/bin/gw_test.sh'
  sleep 75
  echo 'cat /tmp/test.log'
  sleep 3
  echo poweroff
} | timeout 150 qemu-system-arm \
  -M vexpress-a9 -smp 1 -m 512M \
  -kernel "$IMG/zImage" -dtb "$IMG/vexpress-v2p-ca9.dtb" \
  -drive file="$IMG/rootfs.ext2",if=sd,format=raw \
  -append "console=ttyAMA0,115200 rootwait root=/dev/mmcblk0 rw" \
  -net nic,model=lan9118 -net user \
  -nographic -no-reboot > "$LOG" 2>&1

echo "退出码=$?"
echo "================= 测试输出 ================="
sed -E 's/\x1B\[[0-9;]*[mK]//g; s/\r//g' "$LOG" | sed -n '/边缘网关端到端测试/,$p' | head -120

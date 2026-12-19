#!/bin/bash
BR=/home/dev/buildroot-lab/buildroot-2026.08.2
OUT=/home/dev/buildroot-lab/vexpress-a9
DL=/home/dev/buildroot-lab/dl
LOG=/home/dev/buildroot-lab/vexpress-build.log

echo "=== 1. 停止当前构建 ==="
pkill -f "make O=$OUT" 2>/dev/null
sleep 3
pgrep -af "make O=$OUT" || echo "  已停止"

echo ""
echo "=== 2. 找出 host-qemu 相关配置 ==="
grep -n 'HOST_QEMU' "$OUT/.config" | head -10

echo ""
echo "=== 3. 关闭 host-qemu ==="
sed -i 's/^BR2_PACKAGE_HOST_QEMU=y/# BR2_PACKAGE_HOST_QEMU is not set/' "$OUT/.config"
sed -i 's/^BR2_PACKAGE_HOST_QEMU_SYSTEM_MODE=y/# BR2_PACKAGE_HOST_QEMU_SYSTEM_MODE is not set/' "$OUT/.config"
sed -i 's/^BR2_PACKAGE_HOST_QEMU_LINUX_USER_MODE=y/# BR2_PACKAGE_HOST_QEMU_LINUX_USER_MODE is not set/' "$OUT/.config"
grep -n 'HOST_QEMU' "$OUT/.config" | head -10

echo ""
echo "=== 4. olddefconfig 使配置自洽 ==="
cd "$BR" || exit 1
export BR2_DL_DIR="$DL"
make O="$OUT" olddefconfig 2>&1 | tail -3
grep -c 'BR2_PACKAGE_HOST_QEMU=y' "$OUT/.config" | sed 's/^/  仍启用的 host-qemu 项: /'

echo ""
echo "=== 5. 继续构建 ==="
export http_proxy=http://172.22.224.1:7897
export https_proxy=$http_proxy
export no_proxy=localhost,127.0.0.1
: > "$LOG"
setsid nohup make O="$OUT" -j8 >> "$LOG" 2>&1 < /dev/null &
sleep 10
pgrep -af "make O=$OUT" | head -2 || echo "  启动失败"
head -6 "$LOG" 2>/dev/null

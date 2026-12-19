#!/bin/bash
set -u
BR=/home/dev/buildroot-lab/buildroot-2026.08.2
OUT=/home/dev/buildroot-lab/vexpress-a9

cd "$BR" || exit 1

echo "=== 1. 用独立目录应用 vexpress-a9 defconfig ==="
make O="$OUT" qemu_arm_vexpress_defconfig 2>&1 | tail -3

echo ""
echo "=== 2. 关键配置检查 ==="
C="$OUT/.config"
for k in BR2_arm BR2_cortex_a9 BR2_TOOLCHAIN_BUILDROOT BR2_LINUX_KERNEL BR2_TARGET_ROOTFS_EXT2 BR2_PACKAGE_BUSYBOX; do
    printf '  %-28s ' "$k"
    grep -q "^$k=y" "$C" && echo "=y" || echo "(未启用)"
done

echo ""
echo "=== 3. 内核版本与 defconfig ==="
grep -E '^BR2_LINUX_KERNEL_(CUSTOM_TARBALL_LOCATION|DEFCONFIG|DTS)' "$C" | head -5

echo ""
echo "=== 4. 当前磁盘 ==="
df -h / | tail -1

#!/bin/bash
set -u
BR=/home/dev/buildroot-lab/buildroot-2026.08.2
OUT=/home/dev/buildroot-lab/vexpress-a9
DL=/home/dev/buildroot-lab/dl
LOG=/home/dev/buildroot-lab/vexpress-build.log
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
FRAG="$HERE/linux-lab.fragment"

cd "$BR" || exit 1
export BR2_DL_DIR="$DL"
export http_proxy=http://172.22.224.1:7897
export https_proxy=$http_proxy
export no_proxy=localhost,127.0.0.1

echo "=== 1. 拷贝内核配置片段到输出目录 ==="
cp "$FRAG" "$OUT/linux-lab.fragment"
sed -i 's/\r$//' "$OUT/linux-lab.fragment"
wc -l < "$OUT/linux-lab.fragment" | sed 's/^/  行数: /'

echo ""
echo "=== 2. 让 Buildroot 使用这个片段 ==="
if grep -q '^BR2_LINUX_KERNEL_CONFIG_FRAGMENT_FILES=' "$OUT/.config"; then
    sed -i "s|^BR2_LINUX_KERNEL_CONFIG_FRAGMENT_FILES=.*|BR2_LINUX_KERNEL_CONFIG_FRAGMENT_FILES=\"$OUT/linux-lab.fragment\"|" "$OUT/.config"
else
    echo "BR2_LINUX_KERNEL_CONFIG_FRAGMENT_FILES=\"$OUT/linux-lab.fragment\"" >> "$OUT/.config"
fi
grep 'FRAGMENT_FILES' "$OUT/.config"

echo ""
echo "=== 3. 追加用户态工具包 ==="
for p in BR2_PACKAGE_LIBGPIOD BR2_PACKAGE_LIBGPIOD_TOOLS BR2_PACKAGE_I2C_TOOLS BR2_PACKAGE_SPI_TOOLS BR2_PACKAGE_STRACE; do
    grep -q "^$p=y" "$OUT/.config" || echo "$p=y" >> "$OUT/.config"
done
grep -E 'BR2_PACKAGE_(LIBGPIOD|I2C_TOOLS|SPI_TOOLS|STRACE)' "$OUT/.config"

echo ""
echo "=== 4. olddefconfig ==="
make O="$OUT" olddefconfig 2>&1 | tail -2

echo ""
echo "=== 5. 重新构建（内核 + 镜像） ==="
: > "$LOG"
setsid nohup make O="$OUT" -j8 >> "$LOG" 2>&1 < /dev/null &
sleep 10
pgrep -af "make O=$OUT" | head -2 || echo "  启动失败"
head -5 "$LOG"

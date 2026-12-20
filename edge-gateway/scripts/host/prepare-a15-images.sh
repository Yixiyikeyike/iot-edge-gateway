#!/bin/bash
#
# prepare-a15-images.sh —— 准备 vexpress-a15 的镜像目录
#
# 复用 a9 的 zImage 和 rootfs.ext2，只补一份 ca15 设备树。
# 默认路径按本项目环境设置，可用环境变量覆盖：
#   A9_IMAGES    a9 的 images 目录
#   A15_IMAGES   输出目录（默认 ~/buildroot-lab/vexpress-a15/images）
#   A15_DTB      内核构建目录里的 vexpress-v2p-ca15-tc1.dtb
#
# 注意：复制 rootfs.ext2 前请先停掉正在运行的 QEMU，避免拷到写了一半的文件系统。

set -e

A9_IMAGES=${A9_IMAGES:-/home/dev/buildroot-lab/vexpress-a9/images}
A15_IMAGES=${A15_IMAGES:-/home/dev/buildroot-lab/vexpress-a15/images}
A15_DTB=${A15_DTB:-/home/dev/buildroot-lab/vexpress-a9/build/linux-6.18.7/arch/arm/boot/dts/arm/vexpress-v2p-ca15-tc1.dtb}

if [ ! -f "$A15_DTB" ]; then
    echo "找不到 ca15 DTB：$A15_DTB" >&2
    exit 1
fi

mkdir -p "$A15_IMAGES"
cp "$A9_IMAGES/zImage" "$A15_IMAGES/zImage"
cp "$A9_IMAGES/rootfs.ext2" "$A15_IMAGES/rootfs.ext2"
cp "$A15_DTB" "$A15_IMAGES/vexpress-v2p-ca15-tc1.dtb"

cat > "$A15_IMAGES/start-qemu-a15.sh" <<'EOF'
#!/bin/sh
BINARIES_DIR="${0%/*}/"
cd "${BINARIES_DIR}"
exec qemu-system-arm -M vexpress-a15 -cpu cortex-a15 -smp 2 -m 1024M \
    -kernel zImage -dtb vexpress-v2p-ca15-tc1.dtb \
    -drive file=rootfs.ext2,if=sd,format=raw \
    -append "console=ttyAMA0,115200 rootwait root=/dev/mmcblk0 rw" \
    -net nic,model=lan9118 -net user -nographic -no-reboot "$@"
EOF
chmod +x "$A15_IMAGES/start-qemu-a15.sh"

echo "vexpress-a15 images ready: $A15_IMAGES"
ls -lh "$A15_IMAGES"

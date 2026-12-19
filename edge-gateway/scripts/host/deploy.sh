#!/bin/bash
set -u
GW=/home/dev/gateway
OV=$GW/overlay
OUT=/home/dev/buildroot-lab/vexpress-a9
BR=/home/dev/buildroot-lab/buildroot-2026.08.2
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
WSRC="$(cd "$HERE/../.." && pwd)"

echo "=== 1. 同步最新源码并重新编译 ==="
rm -rf "$GW"
mkdir -p "$GW"
cp -r "$WSRC"/. "$GW"/
cd "$GW" || exit 1
export PATH=/home/dev/buildroot-lab/vexpress-a9/host/bin:$PATH
make CROSS=arm-buildroot-linux-gnueabihf- 2>&1 | tail -8

echo ""
echo "=== 2. 更新 overlay ==="
rm -rf "$OV"
mkdir -p "$OV/usr/bin" "$OV/etc/init.d"
cp "$GW/build/gateway"    "$OV/usr/bin/"
cp "$GW/build/sensor_sim" "$OV/usr/bin/"
cp "$GW/build/cmd_sim"    "$OV/usr/bin/"
cp "$GW/deploy/gw_test.sh" "$OV/usr/bin/"
cp "$GW/config/gateway.conf" "$OV/etc/gateway.conf"
cp "$GW/deploy/S99gateway"   "$OV/etc/init.d/S99gateway"
chmod 755 "$OV/usr/bin/"* "$OV/etc/init.d/S99gateway"
chmod 644 "$OV/etc/gateway.conf"
ls -l "$OV/usr/bin/"

echo ""
echo "=== 3. 重新生成镜像 ==="
cd "$BR" || exit 1
export BR2_DL_DIR=/home/dev/buildroot-lab/dl
export http_proxy=http://172.22.224.1:7897
export https_proxy=$http_proxy
make O="$OUT" -j8 2>&1 | tail -6
ls -lh "$OUT/images/rootfs.ext2"

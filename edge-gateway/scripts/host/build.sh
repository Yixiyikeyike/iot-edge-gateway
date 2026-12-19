#!/bin/bash
set -u
# 源码目录 = 本脚本所在目录的上两级（edge-gateway/）
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SRC="$(cd "$HERE/../.." && pwd)"
DST=/home/dev/gateway
STAGING=/home/dev/buildroot-lab/vexpress-a9/staging

echo "=== 1. 依赖库是否已编好 ==="
for h in sqlite3.h MQTTClient.h cjson/cJSON.h; do
    printf '  %-20s ' "$h"
    [ -f "$STAGING/usr/include/$h" ] && echo "有" || echo "缺失"
done
for l in libsqlite3.so libpaho-mqtt3c.so libcjson.so; do
    printf '  %-20s ' "$l"
    ls "$STAGING/usr/lib/$l" >/dev/null 2>&1 && echo "有" || echo "缺失"
done

echo ""
echo "=== 2. 构建状态 ==="
pgrep -af 'make O=' | head -2 || echo "  构建已结束"
ls -lh /home/dev/buildroot-lab/vexpress-a9/images/ 2>/dev/null | tail -4

echo ""
echo "=== 3. 拷贝源码 ==="
rm -rf "$DST"
mkdir -p "$DST"
cp -r "$SRC"/. "$DST"/
find "$DST" -name '*.c' -o -name '*.h' -o -name 'Makefile' | wc -l | sed 's/^/  文件数: /'

echo ""
echo "=== 4. 交叉编译 ==="
cd "$DST" || exit 1
export PATH=/home/dev/buildroot-lab/vexpress-a9/host/bin:$PATH
make CROSS=arm-buildroot-linux-gnueabihf- 2>&1 | tail -40

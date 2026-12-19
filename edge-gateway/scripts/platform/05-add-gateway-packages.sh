#!/bin/bash
set -u
BR=/home/dev/buildroot-lab/buildroot-2026.08.2
OUT=/home/dev/buildroot-lab/vexpress-a9
DL=/home/dev/buildroot-lab/dl
LOG=/home/dev/buildroot-lab/vexpress-build.log

cd "$BR" || exit 1
export BR2_DL_DIR="$DL"
export http_proxy=http://172.22.224.1:7897
export https_proxy=$http_proxy
export no_proxy=localhost,127.0.0.1

echo "=== 加入网关所需软件包 ==="
for p in \
  BR2_PACKAGE_SQLITE \
  BR2_PACKAGE_PAHO_MQTT_C \
  BR2_PACKAGE_CJSON \
  BR2_PACKAGE_MOSQUITTO \
  BR2_PACKAGE_MOSQUITTO_BROKER \
  BR2_PACKAGE_MOSQUITTO_CLIENTS
do
    grep -q "^$p=y" "$OUT/.config" || echo "$p=y" >> "$OUT/.config"
done

# 确保动态库（mosquitto 要求）与 MMU（vexpress 有 MMU）
grep -q '^BR2_STATIC_LIBS=y' "$OUT/.config" && sed -i 's/^BR2_STATIC_LIBS=y/# BR2_STATIC_LIBS is not set/' "$OUT/.config"
grep -q '^BR2_USE_MMU=y' "$OUT/.config" || echo "BR2_USE_MMU=y" >> "$OUT/.config"

echo ""
echo "=== olddefconfig 并检查是否被选中 ==="
make O="$OUT" olddefconfig 2>&1 | tail -2
for p in BR2_PACKAGE_SQLITE BR2_PACKAGE_PAHO_MQTT_C BR2_PACKAGE_CJSON BR2_PACKAGE_MOSQUITTO BR2_PACKAGE_MOSQUITTO_BROKER BR2_PACKAGE_MOSQUITTO_CLIENTS; do
    printf '  %-38s ' "$p"
    grep -q "^$p=y" "$OUT/.config" && echo "=y" || echo "未启用!"
done

echo ""
echo "=== 启动构建 ==="
: > "$LOG"
setsid nohup make O="$OUT" -j8 >> "$LOG" 2>&1 < /dev/null &
sleep 8
pgrep -af "make O=$OUT" | head -2 || echo "启动失败"
tail -3 "$LOG"

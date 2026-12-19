#!/bin/bash
BR=/home/dev/buildroot-lab/buildroot-2026.08.2

echo "=== 相关包是否存在 ==="
for p in sqlite paho-mqtt-c cjson jansson mosquitto; do
    if [ -d "$BR/package/$p" ]; then
        echo "  [有] package/$p"
    else
        echo "  [无] package/$p"
    fi
done

echo ""
echo "=== paho-mqtt-c 配置项 ==="
sed -n '1,60p' "$BR/package/paho-mqtt-c/Config.in" 2>/dev/null

echo ""
echo "=== mosquitto 关键配置 ==="
grep -E 'config BR2_PACKAGE_MOSQUITTO|bool|select|depends' "$BR/package/mosquitto/Config.in" 2>/dev/null | head -20

echo ""
echo "=== sqlite 是否有 CLI ==="
grep -E 'config BR2_PACKAGE_SQLITE' "$BR/package/sqlite/Config.in" 2>/dev/null | head -10

#!/bin/bash
K=$(ls -d /home/dev/buildroot-lab/vexpress-a9/build/linux-* 2>/dev/null | head -1)
echo "=== 内核源码目录: $K ==="
C="$K/.config"

echo ""
echo "=== 1. 关键选项实际值 ==="
for o in CONFIG_MODULES CONFIG_GPIO_SYSFS CONFIG_SPI CONFIG_SPI_PL022 CONFIG_SPI_SPIDEV CONFIG_I2C CONFIG_I2C_VERSATILE CONFIG_I2C_CHARDEV CONFIG_GPIO_PL061; do
    printf '  %-24s ' "$o"
    grep -E "^${o}=|^# ${o} is not set" "$C" 2>/dev/null | head -1 || echo "(未出现)"
done

echo ""
echo "=== 2. 内核里还有 GPIO_SYSFS 这个选项吗 ==="
grep -rn "config GPIO_SYSFS" "$K/drivers/gpio/Kconfig" 2>/dev/null | head -3
grep -A5 "config GPIO_SYSFS" "$K/drivers/gpio/Kconfig" 2>/dev/null | head -8

echo ""
echo "=== 3. vexpress 设备树里有 SPI 节点吗 ==="
grep -c 'spi@' "$K/arch/arm/boot/dts/arm/vexpress-v2p-ca9.dts" 2>/dev/null
grep -i 'spi' "$K/arch/arm/boot/dts/arm/vexpress-v2p-ca9.dts" 2>/dev/null | head -5

echo ""
echo "=== 4. 内核片段是否真的被应用 ==="
ls -l /home/dev/buildroot-lab/vexpress-a9/linux-lab.fragment 2>/dev/null
grep -c 'GPIO_SYSFS' "$C" 2>/dev/null

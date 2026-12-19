#!/bin/sh
#
# gw_test.sh —— 网关端到端功能测试
#
# 自动完成：启动 broker → 启动网关 → 模拟上报 → 查状态/数据库
#           → 下发控制指令 → 触发高温告警 → 配置热加载
# 输出写到 /tmp/test.log

LOG=/tmp/test.log
exec > $LOG 2>&1

echo "=============================================="
echo " 边缘网关端到端测试"
echo "=============================================="

echo ""
echo "===== 1. 环境检查 ====="
for b in mosquitto mosquitto_pub mosquitto_sub sqlite3 gateway sensor_sim cmd_sim wget; do
    printf '  %-16s ' "$b"
    which "$b" 2>/dev/null || echo "(未找到)"
done

echo ""
echo "===== 2. 启动 mosquitto ====="
mkdir -p /var/lib/mosquitto /var/log
cat > /tmp/mosq.conf <<EOF
listener 1883 0.0.0.0
allow_anonymous true
EOF
mosquitto -c /tmp/mosq.conf -d
sleep 2
netstat -lnt 2>/dev/null | grep 1883 || echo "  (netstat 不可用)"

echo ""
echo "===== 3. 启动网关 ====="
/etc/init.d/S99gateway start
sleep 4
echo "--- 网关日志（前 22 行）---"
head -22 /var/log/gateway.log

echo ""
echo "===== 4. 模拟设备上报（正常温湿度）====="
sensor_sim -i 2 > /tmp/sim.log 2>&1 &
SIM=$!
sleep 9
echo "--- 模拟器输出（最后 3 行）---"
tail -3 /tmp/sim.log

echo ""
echo "===== 5. 状态服务（HTTP）====="
wget -qO- http://127.0.0.1:8080/ ; echo

echo ""
echo "===== 6. 数据库落盘检查 ====="
echo -n "  记录数: "; sqlite3 /data/gateway.db "SELECT COUNT(*) FROM telemetry;"
echo "  按来源分组:"
sqlite3 /data/gateway.db "SELECT device, COUNT(*) FROM telemetry GROUP BY device;"
echo "  最近 3 条:"
sqlite3 /data/gateway.db "SELECT id,device,temp,humi FROM telemetry ORDER BY id DESC LIMIT 3;"

echo ""
echo "===== 7. 下发控制指令（下行）====="
for c in "buzzer 1" "servo 90" "led 1"; do
    set -- $c
    cmd_sim -d "$1" -v "$2"
    sleep 1
    echo -n "  执行器状态: "; cat /tmp/actuator_state.json; echo
done

echo ""
echo "===== 8. 触发高温告警 ====="
mosquitto_sub -t gw/alarm -C 1 -W 20 > /tmp/alarm.log 2>&1 &
SUB=$!
sleep 1
kill $SIM 2>/dev/null
sensor_sim -t 45 -u 20 -i 1 > /tmp/sim2.log 2>&1 &
SIM2=$!
sleep 15
echo "--- 高温模拟器输出 ---"
tail -2 /tmp/sim2.log
echo "--- 告警 MQTT 消息 ---"
cat /tmp/alarm.log
echo "--- 网关日志中的告警行 ---"
grep "告警" /var/log/gateway.log | grep -v "上限" | tail -3
echo "--- 执行器状态（蜂鸣器应已自动关闭）---"
cat /tmp/actuator_state.json; echo

echo ""
echo "===== 9. 配置热加载（SIGHUP）====="
sed -i 's/^temp_max.*/temp_max       = 50.0/' /etc/gateway.conf
kill -HUP $(cat /var/run/gateway.pid) 2>/dev/null
sleep 2
grep "热重载" /var/log/gateway.log | tail -2

echo ""
echo "===== 10. 收尾 ====="
kill $SIM2 2>/dev/null
/etc/init.d/S99gateway stop
sleep 1

echo ""
echo "=============================================="
echo " 测试结束"
echo "=============================================="

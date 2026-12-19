#!/bin/bash
#
# api_test.sh —— 用 curl 把服务器接口全部打一遍
#
# 用法：
#   ./test/api_test.sh                 # 默认 http://127.0.0.1:8000
#   ./test/api_test.sh http://10.0.2.2:8000
#
# 前提：服务器已启动，且 MQTT 上有数据来源（fake_gateway.py 或真实网关）

BASE="${1:-http://127.0.0.1:8000}"

echo "=============================================="
echo " 服务器接口测试：$BASE"
echo "=============================================="

echo ""
echo "--- 1. 健康检查 GET /api/health ---"
curl -s "$BASE/api/health"; echo

echo ""
echo "--- 2. 完整状态 GET /api/status ---"
curl -s "$BASE/api/status"; echo

echo ""
echo "--- 3. 四个外设精简值 GET /api/latest ---"
curl -s "$BASE/api/latest"; echo

echo ""
echo "--- 4. 历史遥测 GET /api/history?limit=5 ---"
curl -s "$BASE/api/history?limit=5"; echo

echo ""
echo "--- 5. 告警列表 GET /api/alarms?limit=5 ---"
curl -s "$BASE/api/alarms?limit=5"; echo

echo ""
echo "--- 6. 指令列表 GET /api/commands?limit=5 ---"
curl -s "$BASE/api/commands?limit=5"; echo

echo ""
echo "--- 7. 下发控制：喇叭响 POST /api/control ---"
curl -s -X POST -H 'Content-Type: application/json' \
     -d '{"device":"buzzer","value":1}' "$BASE/api/control"; echo

echo ""
echo "--- 8. 下发控制：舵机 90 度 ---"
curl -s -X POST -H 'Content-Type: application/json' \
     -d '{"device":"servo","value":90}' "$BASE/api/control"; echo

echo ""
echo "--- 9. 等待回执后看状态（应看到 buzzer=1 servo=90）---"
sleep 2
curl -s "$BASE/api/status"; echo

echo ""
echo "--- 10. 参数校验：非法设备（应返回 400）---"
curl -s -o /dev/null -w "HTTP %{http_code}\n" -X POST \
     -H 'Content-Type: application/json' \
     -d '{"device":"motor","value":1}' "$BASE/api/control"

echo "--- 11. 参数校验：舵机超范围（应返回 400）---"
curl -s -o /dev/null -w "HTTP %{http_code}\n" -X POST \
     -H 'Content-Type: application/json' \
     -d '{"device":"servo","value":999}' "$BASE/api/control"

echo "--- 12. 不存在的接口（应返回 404）---"
curl -s -o /dev/null -w "HTTP %{http_code}\n" "$BASE/api/nothing"

echo ""
echo "=============================================="
echo " 测试结束"
echo "=============================================="

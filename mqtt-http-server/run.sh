#!/bin/bash
#
# run.sh —— 启动服务器
#
# 用法：
#   ./run.sh              # 前台运行，INFO 日志
#   ./run.sh -l DEBUG     # 调试模式，打印每条消息
#
# 说明：切到脚本所在目录再启动，这样 config.json 里的相对路径
#       （如 data/server.db）才能按预期落在项目目录下。

cd "$(dirname "$0")" || exit 1

# 如果没有装 paho-mqtt，给出明确提示，而不是抛一堆 ImportError
if ! python3 -c "import paho.mqtt.client" 2>/dev/null; then
    echo "缺少依赖 paho-mqtt，请先执行以下任一命令："
    echo "  sudo apt install python3-paho-mqtt"
    echo "  或  pip install -r requirements.txt"
    exit 1
fi

exec python3 -m server.main --config config.json "$@"

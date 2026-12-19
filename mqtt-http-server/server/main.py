"""
main.py —— 服务器入口

启动流程：
    1. 解析命令行参数、初始化日志
    2. 加载配置
    3. 打开数据库（建表）
    4. 启动 MQTT 桥接（连接 broker、订阅网关主题）
    5. 启动 HTTP 服务（给 Qt 上位机提供接口）
    6. 等信号，收到 SIGINT/SIGTERM 后按相反顺序关闭

为什么 HTTP 服务放在子线程里？
    http.server 的 serve_forever() 是阻塞的。
    如果它在主线程跑，主线程就没法处理信号了。
    所以主线程只做"等待退出信号"，HTTP 用后台线程跑，这是最省心的写法。

运行方式：
    python3 -m server.main --config config.json
"""

import argparse
import logging
import signal
import sys
import threading

from .config import load_config
from .http_api import start_http_server
from .mqtt_bridge import MqttBridge
from .state import SharedState
from .storage import Storage

logger = logging.getLogger("main")


def setup_logging(level: str):
    """日志格式里带时间、级别、模块名，排查问题时能一眼看出是谁打的。"""
    logging.basicConfig(
        level=getattr(logging, level.upper(), logging.INFO),
        format="%(asctime)s [%(levelname)-5s] %(name)-6s: %(message)s",
        datefmt="%Y-%m-%d %H:%M:%S",
    )


def main() -> int:
    parser = argparse.ArgumentParser(description="边缘网关服务器（MQTT -> HTTP）")
    parser.add_argument("-c", "--config", default="config.json", help="配置文件路径")
    parser.add_argument("-l", "--log-level", default="INFO",
                        help="日志级别：DEBUG/INFO/WARNING/ERROR")
    args = parser.parse_args()

    setup_logging(args.log_level)

    # ---------- 1. 配置 ----------
    cfg = load_config(args.config)
    logger.info("配置加载完成：HTTP %s:%d，MQTT %s:%d，数据库 %s",
                cfg.http_host, cfg.http_port, cfg.mqtt_host, cfg.mqtt_port, cfg.db_path)

    # ---------- 2. 共享状态与存储 ----------
    state = SharedState(offline_seconds=cfg.gateway_offline_seconds)
    storage = Storage(cfg.db_path,
                      telemetry_max_rows=cfg.telemetry_max_rows,
                      event_max_rows=cfg.event_max_rows)

    # ---------- 3. MQTT ----------
    mqtt = MqttBridge(cfg, state, storage)
    mqtt.start()

    # ---------- 4. HTTP ----------
    http_server = start_http_server(cfg, state, storage, mqtt)
    http_thread = threading.Thread(target=http_server.serve_forever,
                                   name="http-server", daemon=True)
    http_thread.start()

    # ---------- 5. 等待退出信号 ----------
    stop_event = threading.Event()

    def handle_signal(signum, frame):
        logger.info("收到信号 %s，准备退出", signum)
        stop_event.set()

    signal.signal(signal.SIGINT, handle_signal)    # Ctrl+C
    signal.signal(signal.SIGTERM, handle_signal)   # kill

    logger.info("服务器已就绪：")
    logger.info("  上位机接口  http://<本机IP>:%d/api/status", cfg.http_port)
    logger.info("  浏览器自测  http://localhost:%d/", cfg.http_port)
    logger.info("  控制接口    POST http://<本机IP>:%d/api/control", cfg.http_port)
    logger.info("按 Ctrl+C 退出")

    stop_event.wait()

    # ---------- 6. 优雅退出 ----------
    logger.info("正在关闭...")
    http_server.shutdown()      # 停止接收新请求，等当前请求处理完
    http_server.server_close()
    mqtt.stop()                 # 断开 MQTT（paho 的 loop_stop 会等网络线程退出）
    storage.close()             # 最后关数据库，保证数据落盘

    logger.info("服务器已退出")
    return 0


if __name__ == "__main__":
    sys.exit(main())

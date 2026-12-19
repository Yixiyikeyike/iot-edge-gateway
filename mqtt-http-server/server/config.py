"""
config.py —— 配置文件加载

设计说明：
    配置用 JSON 而不是 ini/yaml，原因有两点：
    1. Python 标准库直接支持，不需要额外依赖；
    2. 嵌套结构表达清晰（http / mqtt / storage 分块），
       以后加字段不会把文件搞乱。

    读取时做了"缺省值兜底"：即使 config.json 少写了某个字段，
    程序也能用内置默认值跑起来，避免"改错一个字段服务就起不来"。
"""

import json
import os


# 内置默认配置：config.json 里缺哪个字段就用这里的值补上
DEFAULTS = {
    "http": {"host": "0.0.0.0", "port": 8000},
    "mqtt": {
        "host": "127.0.0.1",
        "port": 1883,
        "client_id": "server-gw-01",
        "username": "",
        "password": "",
        "keepalive": 30,
        "topics": {
            "telemetry": "gw/telemetry",
            "alarm": "gw/alarm",
            "ack": "gw/ack",
            "command": "cmd/actuator",
        },
    },
    "storage": {
        "db_path": "data/server.db",
        "telemetry_max_rows": 5000,
        "event_max_rows": 1000,
    },
    "gateway": {"offline_seconds": 15},
}


def _merge(defaults: dict, override: dict) -> dict:
    """
    递归合并两个字典：以 defaults 为底，用 override 覆盖。

    这样即使配置文件只写了 {"http": {"port": 9000}}，
    也能保留 http.host 的默认值。
    """
    result = dict(defaults)
    for key, value in (override or {}).items():
        # 以 "_" 开头的字段是给人看的注释，直接忽略
        if key.startswith("_"):
            continue
        if isinstance(value, dict) and isinstance(result.get(key), dict):
            result[key] = _merge(result[key], value)
        else:
            result[key] = value
    return result


class Config:
    """
    配置对象。用属性访问比一直写 cfg["mqtt"]["topics"]["telemetry"] 清爽得多。
    """

    def __init__(self, data: dict):
        self.raw = data

        self.http_host = data["http"]["host"]
        self.http_port = int(data["http"]["port"])

        mqtt_cfg = data["mqtt"]
        self.mqtt_host = mqtt_cfg["host"]
        self.mqtt_port = int(mqtt_cfg["port"])
        self.mqtt_client_id = mqtt_cfg["client_id"]
        self.mqtt_username = mqtt_cfg.get("username", "")
        self.mqtt_password = mqtt_cfg.get("password", "")
        self.mqtt_keepalive = int(mqtt_cfg.get("keepalive", 30))

        topics = mqtt_cfg["topics"]
        self.topic_telemetry = topics["telemetry"]
        self.topic_alarm = topics["alarm"]
        self.topic_ack = topics["ack"]
        self.topic_command = topics["command"]

        storage_cfg = data["storage"]
        self.db_path = storage_cfg["db_path"]
        self.telemetry_max_rows = int(storage_cfg["telemetry_max_rows"])
        self.event_max_rows = int(storage_cfg["event_max_rows"])

        self.gateway_offline_seconds = int(data["gateway"]["offline_seconds"])

    def __repr__(self):
        return (
            f"Config(http={self.http_host}:{self.http_port}, "
            f"mqtt={self.mqtt_host}:{self.mqtt_port}, db={self.db_path})"
        )


def load_config(path: str) -> Config:
    """
    从 JSON 文件加载配置；文件不存在时全部使用默认值。
    """
    data = {}
    if os.path.exists(path):
        with open(path, "r", encoding="utf-8") as f:
            data = json.load(f)
    merged = _merge(DEFAULTS, data)
    return Config(merged)

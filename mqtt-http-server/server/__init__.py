"""
server 包

边缘网关服务器：接收网关的 MQTT 数据，提供 HTTP 接口给 Win11 上的 Qt 上位机。

模块划分：
    config        配置加载
    state         共享状态（最新温湿度、执行器状态、网关在线）
    storage       SQLite 轻量存储
    mqtt_bridge   MQTT 订阅与下发
    http_api      HTTP 接口
    main          入口
"""

__version__ = "1.0.0"

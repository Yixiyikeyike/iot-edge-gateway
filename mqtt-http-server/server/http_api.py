"""
http_api.py —— HTTP 接口（给 Win11 上的 Qt 上位机用，多设备版）

接口一览（全部返回 JSON）：
    GET  /api/health               健康检查
    GET  /api/devices              设备列表：编号、在线、实时温湿度、告警状态
    GET  /api/status               完整快照（设备数组 + 执行器 + 统计）
    GET  /api/latest?device=xxx    单个设备的实时值（不传则取第一个在线设备）
    GET  /api/history?device=xxx&limit=  某设备最近 N 条遥测（画曲线）
    GET  /api/alarms?device=xxx&limit=   告警历史（device 可省略）
    GET  /api/commands?limit=      控制指令历史
    POST /api/control              控制网关本体的执行器（喇叭/舵机）
    GET  /                          浏览器临时测试页（多设备表格 + 控制按钮）

说明：喇叭/舵机是网关板子上的执行器，与具体传感器设备无关，
      所以 /api/control 的语义没有变，仍然是 {"device":"buzzer","value":1}。
"""

import json
import logging
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse, parse_qs

logger = logging.getLogger("http")

# 允许控制的外设及其取值范围（网关本体）
ALLOWED_ACTUATORS = {
    "buzzer": (0, 1),
    "servo": (0, 180),
}


class _Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    # ---------- 基础工具 ----------

    def _send_json(self, data, status=200):
        body = json.dumps(data, ensure_ascii=False).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Access-Control-Allow-Methods", "GET, POST, OPTIONS")
        self.send_header("Access-Control-Allow-Headers", "Content-Type")
        self.end_headers()
        self.wfile.write(body)

    def _send_html(self, html: str, status=200):
        body = html.encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def _read_json_body(self):
        length = int(self.headers.get("Content-Length", "0") or 0)
        if length <= 0:
            return None
        raw = self.rfile.read(length)
        try:
            return json.loads(raw.decode("utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError) as exc:
            logger.warning("请求体不是合法 JSON：%s", exc)
            return None

    def log_message(self, fmt, *args):
        logger.debug("%s - %s", self.address_string(), fmt % args)

    # ---------- 路由 ----------

    def do_OPTIONS(self):
        self.send_response(204)
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Access-Control-Allow-Methods", "GET, POST, OPTIONS")
        self.send_header("Access-Control-Allow-Headers", "Content-Type")
        self.send_header("Content-Length", "0")
        self.end_headers()

    def do_GET(self):
        app = self.server.app
        parsed = urlparse(self.path)
        path = parsed.path
        query = parse_qs(parsed.query)

        def get_limit(default=60):
            try:
                value = int(query.get("limit", [default])[0])
            except (TypeError, ValueError):
                value = default
            return max(1, min(value, 500))

        device = query.get("device", [None])[0]

        if path == "/api/health":
            self._send_json({"ok": True,
                             "mqtt": app.state.snapshot()["mqtt"]["connected"]})
            return

        if path == "/api/devices":
            self._send_json({"items": app.state.device_list()})
            return

        if path == "/api/status":
            data = app.state.snapshot()
            data["stats"] = app.storage.counts()
            # 累计收到的遥测条数（不随滚动清理减少），压测时用来算到达率
            data["stats"]["telemetry_total"] = app.state.telemetry_total()
            self._send_json(data)
            return

        if path == "/api/latest":
            item = (app.state.get_device(device) if device
                    else app.state.first_online_device())
            if item is None:
                self._send_json({"ok": False, "error": "没有可用设备"}, status=404)
                return
            self._send_json({
                "device": item["id"],
                "temp": item["temp"],
                "humi": item["humi"],
                "ts": item["ts"],
                "online": item["online"],
                "alarm_active": item["alarm_active"],
                "actuators": app.state.snapshot()["actuators"],
            })
            return

        if path == "/api/history":
            self._send_json({"items": app.storage.history(get_limit(60), device)})
            return

        if path == "/api/alarms":
            self._send_json({"items": app.storage.alarm_list(get_limit(20), device)})
            return

        if path == "/api/commands":
            self._send_json({"items": app.storage.command_list(get_limit(20))})
            return

        if path == "/":
            self._send_html(INDEX_HTML)
            return

        self._send_json({"ok": False, "error": "接口不存在"}, status=404)

    def do_POST(self):
        app = self.server.app
        path = urlparse(self.path).path

        if path != "/api/control":
            self._send_json({"ok": False, "error": "接口不存在"}, status=404)
            return

        body = self._read_json_body()
        if not isinstance(body, dict):
            self._send_json({"ok": False, "error": "请求体必须是 JSON 对象"}, status=400)
            return

        device = body.get("device")
        value = body.get("value")

        if device not in ALLOWED_ACTUATORS:
            self._send_json(
                {"ok": False, "error": f"device 只支持 {list(ALLOWED_ACTUATORS)}"},
                status=400,
            )
            return

        if not isinstance(value, int):
            self._send_json({"ok": False, "error": "value 必须是整数"}, status=400)
            return

        low, high = ALLOWED_ACTUATORS[device]
        if not (low <= value <= high):
            self._send_json(
                {"ok": False, "error": f"{device} 的取值范围是 {low}~{high}"},
                status=400,
            )
            return

        now = int(time.time())
        command_id = app.storage.add_command(now, device, value)

        if not app.mqtt.publish_command(device, value):
            self._send_json(
                {"ok": False, "error": "MQTT 未连接，指令未发出", "command_id": command_id},
                status=503,
            )
            return

        self._send_json({
            "ok": True,
            "command_id": command_id,
            "sent": {"device": device, "value": value},
            "note": "指令已发给网关，执行结果请轮询 /api/status",
        })


# 简易网页：多设备表格 + 下拉切换 + 控制按钮（不装 Qt 也能验证）
INDEX_HTML = """<!DOCTYPE html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<title>边缘网关服务器 - 多设备测试页</title>
<style>
  body { font-family: sans-serif; background:#111; color:#eee; padding:24px; }
  .card { background:#1d1d1d; border-radius:10px; padding:16px 20px; margin-bottom:16px; max-width:760px; }
  table { width:100%; border-collapse:collapse; }
  th, td { text-align:left; padding:6px 8px; border-bottom:1px solid #333; }
  th { color:#888; font-weight:normal; }
  .val { color:#4fc3f7; font-weight:bold; }
  .on { color:#66bb6a; } .off { color:#ef5350; } .warn { color:#ffa726; }
  button { padding:8px 16px; margin-right:8px; border-radius:6px; border:0; cursor:pointer; }
</style>
</head>
<body>
<h2>边缘网关服务器 · 多设备测试页</h2>

<div class="card">
  <table>
    <thead><tr><th>设备</th><th>在线</th><th>温度</th><th>湿度</th><th>最后更新</th></tr></thead>
    <tbody id="devices"><tr><td colspan="5">等待数据…</td></tr></tbody>
  </table>
</div>

<div class="card">
  <button onclick="ctl('buzzer',1)">喇叭响</button>
  <button onclick="ctl('buzzer',0)">喇叭停</button>
  <button onclick="ctl('servo',90)">舵机 90°</button>
  <button onclick="ctl('servo',0)">舵机归零</button>
  <span id="ack" style="margin-left:12px;color:#888"></span>
</div>

<script>
function fmt(v, unit) { return (v === null || v === undefined) ? '--' : v.toFixed(1) + unit; }
async function refresh() {
  try {
    const d = await (await fetch('/api/status')).json();
    const rows = d.devices.map(x => `
      <tr>
        <td>${x.id}</td>
        <td class="${x.online ? 'on' : 'off'}">${x.online ? '在线' : '离线'}</td>
        <td class="val">${fmt(x.temp, ' ℃')}</td>
        <td class="val">${fmt(x.humi, ' %')}</td>
        <td class="${x.alarm_active ? 'warn' : ''}">${x.last_seen_ago}s 前${x.alarm_active ? ' · 告警' : ''}</td>
      </tr>`).join('');
    document.getElementById('devices').innerHTML = rows || '<tr><td colspan="5">暂无设备</td></tr>';
    const a = d.last_ack;
    document.getElementById('ack').textContent = a ? `最近回执：${a.device}=${a.value} ${a.result}` : '';
  } catch (e) { console.log(e); }
}
async function ctl(device, value) {
  await fetch('/api/control', {
    method: 'POST',
    headers: {'Content-Type': 'application/json'},
    body: JSON.stringify({device, value})
  });
  setTimeout(refresh, 300);
}
refresh();
setInterval(refresh, 1000);
</script>
</body>
</html>
"""


class AppContext:
    def __init__(self, state, storage, mqtt, cfg):
        self.state = state
        self.storage = storage
        self.mqtt = mqtt
        self.cfg = cfg


def start_http_server(cfg, state, storage, mqtt):
    server = ThreadingHTTPServer((cfg.http_host, cfg.http_port), _Handler)
    server.daemon_threads = True
    server.app = AppContext(state, storage, mqtt, cfg)
    logger.info("HTTP 服务已启动：http://%s:%d/", cfg.http_host, cfg.http_port)
    return server

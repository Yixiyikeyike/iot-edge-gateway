"""
storage.py —— 轻量存储（SQLite）

存三类数据：
    telemetry  遥测（时间、设备、温度、湿度）
    alarms     告警（时间、类型、实测值、阈值）
    commands   下发的控制指令（时间、设备、值、执行结果）

为什么用 SQLite 而不是 MySQL/Redis？
    服务器只服务"单网关 + 单上位机"，数据量很小（一天几万条），
    SQLite 是 Python 标准库自带的，零部署、零配置，
    一个文件就是全部数据，拷走就能备份，非常适合这个项目的规模。

滚动窗口：
    遥测只保留最近 N 条（默认 5000），告警/指令各保留 1000 条，
    避免长期运行把磁盘写满。删除策略是"按 id 倒序保留最新 N 条"。

线程安全：
    sqlite3 的连接默认不能跨线程使用。这里连接只创建一次，
    加 check_same_thread=False，并用一把 threading.Lock 把所有 SQL 串行化。
    我们的 QPS 很低，串行完全够用，换来的是"绝不会出现并发写坏库"。
"""

import os
import sqlite3
import threading
import time


class Storage:
    def __init__(self, db_path: str, telemetry_max_rows: int = 5000,
                 event_max_rows: int = 1000):
        self._db_path = db_path
        self._telemetry_max_rows = telemetry_max_rows
        self._event_max_rows = event_max_rows
        self._lock = threading.Lock()

        self._insert_counter = 0

        # 确保数据目录存在（首次运行时 data/ 目录可能不存在）
        directory = os.path.dirname(db_path)
        if directory:
            os.makedirs(directory, exist_ok=True)

        self._conn = sqlite3.connect(db_path, check_same_thread=False)
        # 返回的行可以用列名访问（row["temp"] 而不是 row[2]），可读性更好
        self._conn.row_factory = sqlite3.Row
        # WAL 模式：读写不互相阻塞，掉电时也比默认模式安全
        self._conn.execute("PRAGMA journal_mode=WAL;")
        self._conn.execute("PRAGMA synchronous=NORMAL;")

        self._init_schema()

    def _init_schema(self):
        """建表 + 建索引。IF NOT EXISTS 保证重复启动不会报错。"""
        with self._lock:
            self._conn.executescript(
                """
                CREATE TABLE IF NOT EXISTS telemetry (
                    id     INTEGER PRIMARY KEY AUTOINCREMENT,
                    ts     INTEGER NOT NULL,   -- 采集时间（epoch 秒）
                    device TEXT    NOT NULL,   -- 设备名
                    temp   REAL,               -- 温度
                    humi   REAL                -- 湿度
                );
                CREATE INDEX IF NOT EXISTS idx_telemetry_ts ON telemetry(ts);
                -- 多设备后最常见的查询是“某设备最近 N 条”，复合索引避免全表扫描
                CREATE INDEX IF NOT EXISTS idx_telemetry_device_ts
                    ON telemetry(device, ts);

                CREATE TABLE IF NOT EXISTS alarms (
                    id        INTEGER PRIMARY KEY AUTOINCREMENT,
                    ts        INTEGER NOT NULL,
                    type      TEXT    NOT NULL,  -- temp_high / humi_high
                    device    TEXT,
                    value     REAL,              -- 触发时的实际值
                    limit_val REAL               -- 阈值
                );

                CREATE TABLE IF NOT EXISTS commands (
                    id      INTEGER PRIMARY KEY AUTOINCREMENT,
                    ts      INTEGER NOT NULL,    -- 下发时间
                    device  TEXT    NOT NULL,    -- buzzer / servo
                    value   INTEGER NOT NULL,
                    result  TEXT,                -- ok / error / NULL(还没回执)
                    ack_ts  INTEGER              -- 回执时间
                );
                """
            )
            self._conn.commit()

    # ---------- 写入 ----------

    def add_telemetry(self, ts: int, device: str, temp: float, humi: float):
        with self._lock:
            self._conn.execute(
                "INSERT INTO telemetry(ts, device, temp, humi) VALUES(?,?,?,?)",
                (ts, device, temp, humi),
            )
            self._conn.commit()
        self._maybe_cleanup()

    def add_alarm(self, ts: int, alarm_type: str, device: str,
                  value: float, limit_value: float):
        with self._lock:
            self._conn.execute(
                "INSERT INTO alarms(ts, type, device, value, limit_val) "
                "VALUES(?,?,?,?,?)",
                (ts, alarm_type, device, value, limit_value),
            )
            self._conn.commit()

    def add_command(self, ts: int, device: str, value: int) -> int:
        """记录一条下发指令，返回自增 id（HTTP 响应里要告诉上位机）。"""
        with self._lock:
            cur = self._conn.execute(
                "INSERT INTO commands(ts, device, value) VALUES(?,?,?)",
                (ts, device, value),
            )
            self._conn.commit()
            return int(cur.lastrowid)

    def update_command_ack(self, device: str, result: str, ack_ts: int):
        """
        用回执更新"最近一条还没回执的同设备指令"。

        为什么按 device 找而不是按 id 找？
            网关的 gw/ack 报文里没有指令 id，只有 device/value/result。
            单网关单上位机场景下，同一时刻只会有一条待确认指令，
            所以按 device 找最近一条即可。
        """
        with self._lock:
            row = self._conn.execute(
                "SELECT id FROM commands WHERE device=? AND result IS NULL "
                "ORDER BY id DESC LIMIT 1",
                (device,),
            ).fetchone()
            if row is not None:
                self._conn.execute(
                    "UPDATE commands SET result=?, ack_ts=? WHERE id=?",
                    (result, ack_ts, row["id"]),
                )
                self._conn.commit()

    # ---------- 查询 ----------

    def history(self, limit: int = 60, device: str = None):
        """
        最近 N 条遥测，按时间正序返回（方便上位机直接画曲线）。
        device 不为空时只查该设备（多设备下的常规用法）。
        """
        with self._lock:
            if device:
                rows = self._conn.execute(
                    "SELECT ts, device, temp, humi FROM telemetry "
                    "WHERE device = ? ORDER BY id DESC LIMIT ?",
                    (device, limit),
                ).fetchall()
            else:
                rows = self._conn.execute(
                    "SELECT ts, device, temp, humi FROM telemetry "
                    "ORDER BY id DESC LIMIT ?",
                    (limit,),
                ).fetchall()
        # 倒序查出来后反转，变成"时间从旧到新"
        return [dict(r) for r in reversed(rows)]

    def alarm_list(self, limit: int = 20, device: str = None):
        with self._lock:
            if device:
                rows = self._conn.execute(
                    "SELECT ts, type, device, value, limit_val FROM alarms "
                    "WHERE device = ? ORDER BY id DESC LIMIT ?",
                    (device, limit),
                ).fetchall()
            else:
                rows = self._conn.execute(
                    "SELECT ts, type, device, value, limit_val FROM alarms "
                    "ORDER BY id DESC LIMIT ?",
                    (limit,),
                ).fetchall()
        return [dict(r) for r in rows]

    def command_list(self, limit: int = 20):
        with self._lock:
            rows = self._conn.execute(
                "SELECT id, ts, device, value, result, ack_ts FROM commands "
                "ORDER BY id DESC LIMIT ?",
                (limit,),
            ).fetchall()
        return [dict(r) for r in rows]

    def counts(self):
        """统计各表行数，给 /api/status 的 stats 字段用。"""
        with self._lock:
            telemetry = self._conn.execute(
                "SELECT COUNT(*) AS n FROM telemetry").fetchone()["n"]
            alarms = self._conn.execute(
                "SELECT COUNT(*) AS n FROM alarms").fetchone()["n"]
            commands = self._conn.execute(
                "SELECT COUNT(*) AS n FROM commands").fetchone()["n"]
        return {"telemetry": telemetry, "alarms": alarms, "commands": commands}

    # ---------- 滚动清理 ----------

    def _maybe_cleanup(self):
        """
        每写入 50 条遥测做一次清理（不是每条都清，减少写放大）。
        """
        self._insert_counter += 1
        if self._insert_counter % 50 != 0:
            return
        self.cleanup()

    def cleanup(self):
        """按条数裁剪：遥测保留最新 N 条，告警/指令各保留最新 M 条。"""
        with self._lock:
            self._conn.execute(
                "DELETE FROM telemetry WHERE id NOT IN "
                "(SELECT id FROM telemetry ORDER BY id DESC LIMIT ?)",
                (self._telemetry_max_rows,),
            )
            self._conn.execute(
                "DELETE FROM alarms WHERE id NOT IN "
                "(SELECT id FROM alarms ORDER BY id DESC LIMIT ?)",
                (self._event_max_rows,),
            )
            self._conn.execute(
                "DELETE FROM commands WHERE id NOT IN "
                "(SELECT id FROM commands ORDER BY id DESC LIMIT ?)",
                (self._event_max_rows,),
            )
            self._conn.commit()

    def close(self):
        with self._lock:
            self._conn.close()

#!/usr/bin/env python3
"""
db_dump.py —— 快速查看服务器数据库内容

WSL 里没装 sqlite3 命令行也能用（纯 Python 标准库）。

用法：
    python3 scripts/db_dump.py                    # 默认看 data/server.db
    python3 scripts/db_dump.py /path/to/server.db # 指定数据库
"""

import sqlite3
import sys
import time

db_path = sys.argv[1] if len(sys.argv) > 1 else "data/server.db"

conn = sqlite3.connect(db_path)
conn.row_factory = sqlite3.Row


def fmt_ts(ts):
    """epoch 秒转成可读时间。"""
    if ts is None:
        return "-"
    return time.strftime("%Y-%m-%d %H:%M:%S", time.localtime(ts))


print(f"数据库：{db_path}\n")

print("=== 各表行数 ===")
for table in ("telemetry", "alarms", "commands"):
    n = conn.execute(f"SELECT COUNT(*) FROM {table}").fetchone()[0]
    print(f"  {table:<10} {n} 条")

print("\n=== 遥测按设备分组 ===")
for row in conn.execute("SELECT device, COUNT(*) AS n FROM telemetry GROUP BY device"):
    print(f"  {row['device']:<14} {row['n']} 条")

print("\n=== 最近 5 条遥测 ===")
for row in conn.execute(
        "SELECT ts, device, temp, humi FROM telemetry ORDER BY id DESC LIMIT 5"):
    print(f"  {fmt_ts(row['ts'])}  {row['device']:<12} {row['temp']:>6.1f}℃  {row['humi']:>6.1f}%")

print("\n=== 最近 5 条告警 ===")
rows = conn.execute(
    "SELECT ts, type, device, value, limit_val FROM alarms ORDER BY id DESC LIMIT 5"
).fetchall()
if not rows:
    print("  (无)")
for row in rows:
    print(f"  {fmt_ts(row['ts'])}  {row['type']:<10} {row['value']:.1f} / 阈值 {row['limit_val']:.1f}")

print("\n=== 最近 5 条指令 ===")
rows = conn.execute(
    "SELECT ts, device, value, result, ack_ts FROM commands ORDER BY id DESC LIMIT 5"
).fetchall()
if not rows:
    print("  (无)")
for row in rows:
    print(f"  {fmt_ts(row['ts'])}  {row['device']:<8}={row['value']:<4} "
          f"结果={row['result'] or '待回执'}  回执时间={fmt_ts(row['ack_ts'])}")

conn.close()

#!/bin/bash
BR=/home/dev/buildroot-lab/buildroot-2026.08.2
OUT=/home/dev/buildroot-lab/vexpress-a9
DL=/home/dev/buildroot-lab/dl
LOG=/home/dev/buildroot-lab/vexpress-build.log

cd "$BR" || exit 1
mkdir -p "$DL"

export http_proxy=http://172.22.224.1:7897
export https_proxy=$http_proxy
export ftp_proxy=$http_proxy
export no_proxy=localhost,127.0.0.1
export BR2_DL_DIR="$DL"

echo "=== 清理可能残留的旧进程 ==="
pkill -f 'make.*vexpress-a9' 2>/dev/null || true
sleep 1

echo "=== 启动构建（日志 $LOG） ==="
: > "$LOG"
setsid nohup make O="$OUT" -j8 >> "$LOG" 2>&1 < /dev/null &
sleep 12

echo "  make 进程:"
pgrep -af "make O=$OUT" | head -2 || echo "  (未启动!)"
echo ""
echo "  --- 日志前 8 行 ---"
head -8 "$LOG" 2>/dev/null

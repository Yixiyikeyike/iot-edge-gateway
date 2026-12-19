#!/bin/bash
LOG=/home/dev/buildroot-lab/vexpress-build.log
OUT=/home/dev/buildroot-lab/vexpress-a9

strip_ansi() { sed -E 's/\x1B\[[0-9;]*[mK]//g'; }

echo "=== 进程 ==="
pgrep -af "make O=$OUT" | head -2 || echo "  make 已结束"

echo ""
echo "=== 已完成阶段数 / 最近 6 个 ==="
strip_ansi < "$LOG" 2>/dev/null | grep -cE '^>>> '
strip_ansi < "$LOG" 2>/dev/null | grep -E '^>>> ' | tail -6

echo ""
echo "=== 体积 ==="
printf '  output: '; du -sh "$OUT" 2>/dev/null | cut -f1

echo ""
echo "=== 错误检查 ==="
strip_ansi < "$LOG" 2>/dev/null | grep -iE '^\*\*\*|Error [0-9]+$|No rule to make|fatal error' \
  | grep -viE 'ignored|libext2fs\.dvi' | tail -4 || true
echo "(空=无阻塞错误)"

echo ""
echo "=== images ==="
ls -lh "$OUT/images/" 2>/dev/null | tail -6 || echo "  尚未生成"

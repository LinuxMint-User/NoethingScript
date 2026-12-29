#!/usr/bin/env bash
# 基线跑测：用 nscli 逐个跑 tests/<base>.ns，对比 .test-baseline/<base>.out，输出差异统计。
# 用法: bash c99/tests/run_baseline.sh [nscli 路径]   环境变量 STRICT=1 时，有差异则退出码 1
set -u

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
C99_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
ROOT="$(cd "$C99_DIR/.." && pwd)"
NSBIN="${1:-$C99_DIR/build/nscli}"

case "$NSBIN" in
  /*) ;;
  *) NSBIN="$(cd "$(dirname "$NSBIN")" && pwd)/$(basename "$NSBIN")" ;;
esac

if [ ! -x "$NSBIN" ]; then
  echo "nscli 不存在或不可执行: $NSBIN (先 make)" >&2
  exit 2
fi

STRICT="${STRICT:-0}"
tmp="$(mktemp)"
trap 'rm -f "$tmp"' EXIT

fail=0
cnt=0
for out in "$ROOT"/.test-baseline/*.out; do
  base="$(basename "$out" .out)"
  src="$ROOT/tests/$base.ns"
  "$NSBIN" "$src" > "$tmp" 2>&1
  cnt=$((cnt + 1))
  if ! diff -q "$out" "$tmp" >/dev/null 2>&1; then
    echo "DIFF: $base"
    fail=$((fail + 1))
  fi
done
echo "ns tests: $cnt, diffs: $fail"

if [ "$STRICT" = "1" ] && [ "$fail" -ne 0 ]; then
  exit 1
fi
exit 0

#!/usr/bin/env bash
# V0 benchmark runner. Usage:
#   tools/v0/run_bench.sh /path/to/godot [extra args passed to the scene...]
# Runs the three modes (discard, handoff, gpucopy) and prints the summary.
# Results go to tools/v0/results/<godot version>/.
set -euo pipefail
GODOT="${1:?path to the Godot 4.6/4.7 binary}"
shift || true
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
VERSION="$("$GODOT" --version | cut -d. -f1-3)"
OUT="$ROOT/tools/v0/results/$VERSION"
mkdir -p "$OUT"
"$GODOT" --headless --editor --quit --path "$ROOT" >/dev/null 2>&1 || true   # import once
for MODE in discard handoff gpucopy; do
  echo "--- $VERSION / $MODE"
  "$GODOT" --audio-driver Dummy --path "$ROOT" -- --mode="$MODE" --out="$OUT/$MODE.csv" "$@" \
    | grep '^V0:' || true
done
python3 "$ROOT/tools/v0/analyze.py" "$OUT"/discard.csv "$OUT"/handoff.csv "$OUT"/gpucopy.csv | tee "$OUT/summary.txt"

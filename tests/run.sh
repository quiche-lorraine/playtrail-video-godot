#!/usr/bin/env bash
# Headless tests. Usage: tests/run.sh /path/to/godot
# Requires the extension to be built (addons/playtrail_video/bin/).
# Fails on any failed check and on any engine or script error in the output.
set -euo pipefail
GODOT="${1:?path to the Godot binary}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
status=0

run() { # run <project dir> <script>
  local out
  out="$("$GODOT" --headless --path "$1" -s "$2" 2>&1)" || status=1
  echo "$out"
  LAST_OUT="$out"
  if grep -qE "^(ERROR|SCRIPT ERROR|USER ERROR)" <<<"$out"; then
    echo "FAIL - errors in the output"
    status=1
  fi
}

echo "== $("$GODOT" --version) =="
"$GODOT" --headless --path "$ROOT" --import >/dev/null 2>&1 || true
echo "-- with the addon"
run "$ROOT" res://tests/test_extension.gd
# Rule: an error disables capture and is reported by a single warning.
check_single_warning() {
  local warnings
  warnings="$(grep -c "WARNING: PlaytrailVideo" <<<"$LAST_OUT" || true)"
  if [ "$warnings" -gt 1 ]; then
    echo "FAIL - $warnings PlaytrailVideo warnings, at most one expected"
    status=1
  fi
}
check_single_warning

echo "-- public API"
run "$ROOT" res://tests/test_api.gd
check_single_warning

echo "-- without the addon"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
cp "$ROOT/project.godot" "$TMP/"
mkdir -p "$TMP/tests"
cp "$ROOT/tests/test_without_addon.gd" "$TMP/tests/"
"$GODOT" --headless --path "$TMP" --import >/dev/null 2>&1 || true
run "$TMP" res://tests/test_without_addon.gd

exit $status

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

echo "-- clips (ring buffer, MP4)"
run "$ROOT" res://tests/test_clips.gd
check_single_warning
# Each clip must be a valid H.264 MP4 that decodes without error, with the
# duration the module reported (ffprobe and ffmpeg are test tools only).
check_clips() {
  if ! command -v ffprobe >/dev/null || ! command -v ffmpeg >/dev/null; then
    echo "skip - ffprobe/ffmpeg not installed, clip files not checked"
    return
  fi
  while read -r _ duration clip; do
    probe="$(ffprobe -v error -select_streams v:0 -show_entries stream=codec_name,width,height \
      -show_entries format=duration -of default=noprint_wrappers=1 "$clip" 2>&1 </dev/null)" || true
    # Variable frame rate: decoded with the clip's own timestamps, which must
    # strictly increase.
    errors="$(ffmpeg -nostdin -v error -i "$clip" -fps_mode passthrough -enc_time_base:v demux -f null - 2>&1)" || true
    errors+="$(ffprobe -v error -select_streams v:0 -show_entries packet=dts -of csv=p=0 "$clip" </dev/null \
      | awk 'NR > 1 && $1 <= prev { print "dts " $1 " after " prev; exit } { prev = $1 }')" || true
    actual="$(sed -n 's/^duration=//p' <<<"$probe")"
    if grep -q "codec_name=h264" <<<"$probe" && [ -z "$errors" ] \
        && awk -v a="$actual" -v b="$duration" 'BEGIN { d = a - b; exit !(d < 0.1 && d > -0.1) }'; then
      echo "ok   - $(basename "$clip"): h264, decodes cleanly, ${actual}s"
    else
      echo "FAIL - $(basename "$clip"): $probe $errors (expected ${duration}s)"
      status=1
    fi
    rm -f "$clip"
  done < <(grep '^CLIP ' <<<"$LAST_OUT")
}
check_clips

echo "-- segments"
run "$ROOT" res://tests/test_segments.gd
check_single_warning
check_clips

echo "-- VA-API encoder"
run "$ROOT" res://tests/test_vaapi.gd
check_single_warning
check_clips

echo "-- performance guard"
run "$ROOT" res://tests/test_guard.gd
check_single_warning

echo "-- quitting while a clip is written"
run "$ROOT" res://tests/test_shutdown.gd
ended_at="$(date +%s%3N)"
quit_at="$(sed -n 's/^QUIT_AT //p' <<<"$LAST_OUT")"
if [ -n "$quit_at" ] && [ $((ended_at - quit_at)) -lt 1500 ]; then
  echo "ok   - the process ended $((ended_at - quit_at)) ms after quit() (engine shutdown included)"
else
  echo "FAIL - the process took $((ended_at - ${quit_at:-0})) ms to end after quit()"
  status=1
fi

echo "-- without the addon"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
cp "$ROOT/project.godot" "$TMP/"
mkdir -p "$TMP/tests"
cp "$ROOT/tests/test_without_addon.gd" "$TMP/tests/"
"$GODOT" --headless --path "$TMP" --import >/dev/null 2>&1 || true
run "$TMP" res://tests/test_without_addon.gd

exit $status

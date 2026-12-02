#!/usr/bin/env bash
# Windows CI (Git Bash): runs Godot with the given arguments, fails on a
# non-zero exit or an error in the output, then checks every clip the script
# printed as "CLIP <duration> <path>" with ffprobe and ffmpeg (test tools,
# never shipped).
set -u
out="$("$@" 2>&1)" || status=$?
echo "$out"
[ "${status:-0}" -eq 0 ] || { echo "FAIL - exit status ${status}"; exit 1; }
if grep -qE "^(ERROR|SCRIPT ERROR)" <<<"$out"; then echo "FAIL - errors in the output"; exit 1; fi
export PATH="$PATH:/c/ProgramData/chocolatey/bin"
clips="$(grep '^CLIP ' <<<"$out" || true)"
[ -n "$clips" ] || { echo "FAIL - no clip"; exit 1; }
while read -r _ _duration clip; do
  clip="$(cygpath -u "$clip" 2>/dev/null || echo "$clip")"
  ffprobe -v error -select_streams v:0 -show_entries stream=codec_name,width,height,profile \
    -show_entries format=duration -of default=noprint_wrappers=1 "$clip" </dev/null
  # Clips follow the real capture times (variable frame rate): decode them
  # with their own timestamps, and check that those strictly increase.
  errors="$(ffmpeg -nostdin -v error -i "$clip" -fps_mode passthrough -enc_time_base:v demux -f null - 2>&1)"
  [ -z "$errors" ] || { echo "FAIL - decoding errors: $errors"; exit 1; }
  order="$(ffprobe -v error -select_streams v:0 -show_entries packet=dts -of csv=p=0 "$clip" </dev/null \
    | awk 'NR > 1 && $1 <= prev { print "dts " $1 " after " prev; exit } { prev = $1 }')"
  [ -z "$order" ] || { echo "FAIL - timestamps not increasing: $order"; exit 1; }
  # A key frame (IDR) every 2 s: clips start on one, so rarer key frames make
  # clips longer than asked (a hardware encoder may ignore the GOP size).
  gap="$(ffprobe -v error -select_streams v:0 -show_entries packet=pts_time,flags -of csv=p=0 "$clip" </dev/null \
    | awk -F, '$2 ~ /K/ { if (seen && $1 - last > max) max = $1 - last; last = $1; seen = 1 } END { printf "%.2f", max }')"
  awk -v g="$gap" 'BEGIN { exit !(g <= 2.6) }' || { echo "FAIL - key frames ${gap} s apart (2 s expected)"; exit 1; }
  echo "ok   - key frames at most ${gap} s apart"
  echo "ok   - $(basename "$clip") decodes cleanly"
done <<<"$clips"

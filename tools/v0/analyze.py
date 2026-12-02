#!/usr/bin/env python3
"""Summarise V0 benchmark CSV files (one per run) produced by demo/v0_capture_bench.

Usage: analyze.py RUN.csv [RUN.csv ...]
For each run, prints per-phase statistics and the ON-OFF overhead on the main thread.
"""
import csv
import json
import math
import statistics as st
import sys
from pathlib import Path


def pct(values, p):
    if not values:
        return float("nan")
    v = sorted(values)
    k = (len(v) - 1) * p
    lo, hi = math.floor(k), math.ceil(k)
    return v[lo] + (v[hi] - v[lo]) * (k - lo)


def summarise(path):
    rows = [r for r in csv.DictReader(open(path)) if r["in_warmup"] == "0"]
    meta_path = Path(path).with_suffix(".json")
    meta = json.loads(meta_path.read_text()) if meta_path.exists() else {}
    out = {"run": Path(path).stem, "meta": meta}
    for name, ph in (("off", "0"), ("on", "1")):
        sel = [r for r in rows if r["phase"] == ph]
        draw = [int(r["draw_us"]) for r in sel]
        busy = [int(r["busy_us"]) for r in sel]
        script = [int(r["req_us"]) + int(r["cb_us"]) for r in sel]
        cap = [r for r in sel if int(r["requests"]) > 0]
        out[name] = {
            "frames": len(sel),
            "capture_frames": len(cap),
            "draw_mean": st.mean(draw) if draw else float("nan"),
            "draw_p95": pct(draw, 0.95),
            "busy_mean": st.mean(busy) if busy else float("nan"),
            "busy_p95": pct(busy, 0.95),
            "script_mean": st.mean(script) if script else 0.0,
            "script_p95": pct(script, 0.95),
            "req_mean_per_capture": st.mean(int(r["req_us"]) for r in cap) if cap else 0.0,
            "req_p95_per_capture": pct([int(r["req_us"]) for r in cap], 0.95) if cap else 0.0,
        }
        cbs = [int(r["cb_us"]) for r in sel if int(r["callbacks"]) > 0]
        out[name]["cb_mean_per_callback"] = st.mean(cbs) if cbs else 0.0
        out[name]["cb_p95_per_callback"] = pct(cbs, 0.95) if cbs else 0.0
        # Standard error of the mean, to judge whether the A/B delta is above noise.
        out[name]["busy_sem"] = (st.stdev(busy) / math.sqrt(len(busy))) if len(busy) > 1 else float("nan")
    out["overhead_busy_mean"] = out["on"]["busy_mean"] - out["off"]["busy_mean"]
    out["overhead_busy_p95"] = out["on"]["busy_p95"] - out["off"]["busy_p95"]
    out["overhead_sem"] = math.sqrt(out["on"]["busy_sem"] ** 2 + out["off"]["busy_sem"] ** 2)
    return out


def main(paths):
    results = [summarise(p) for p in paths]
    for r in results:
        m = r["meta"]
        print(f"== {r['run']}  Godot {m.get('godot')}  {m.get('adapter')}  mode={m.get('mode')}  "
              f"capture_hz={m.get('capture_hz')}  scene={m.get('scene')}")
        for ph in ("off", "on"):
            s = r[ph]
            print(f"  {ph:3}: frames={s['frames']:5d} captures={s['capture_frames']:5d} "
                  f"busy mean={s['busy_mean']/1000:7.2f} ms p95={s['busy_p95']/1000:7.2f} ms | "
                  f"draw mean={s['draw_mean']/1000:7.2f} ms | script mean={s['script_mean']:6.1f} us "
                  f"p95={s['script_p95']:6.1f} us")
        on = r["on"]
        print(f"  request() per capture: mean={on['req_mean_per_capture']:.1f} us p95={on['req_p95_per_capture']:.1f} us; "
              f"callback per call: mean={on['cb_mean_per_callback']:.1f} us p95={on['cb_p95_per_callback']:.1f} us")
        print(f"  request errors={m.get('request_errors', 0)}\n  ON-OFF busy: mean={r['overhead_busy_mean']/1000:+.3f} ms (+/- {r['overhead_sem']/1000:.3f}) "
              f"p95={r['overhead_busy_p95']/1000:+.3f} ms; memcpy 3.7 MB = {m.get('memcpy_3_7mb_us')} us")
    return results


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    main(sys.argv[1:])

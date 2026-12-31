#!/usr/bin/env python3
"""Phase 3.7-D Fast External Visual Freshness Verification via Python Xlib (>=30 Hz).

Uses --visual-beacon on bamboviz (alternates viewport background per unique committed seq)
and --visual-beacon on ros2_test_publisher (alternates beacon cluster for RViz2).
Runs strictly SEPARATE from CPU/memory benchmarks so capture load never contaminates them.
"""

import csv
import os
import signal
import subprocess
import sys
import time
from pathlib import Path

import numpy as np
from Xlib import X, display

ROOT = Path(__file__).resolve().parent.parent
APP = ROOT / "build" / "bamboviz_app"
PUB = ROOT / "build" / "bamboviz_test_publisher"
OUT_CSV = ROOT / "results" / "phase_3_7" / "benchmarks" / "visual_freshness_xlib.csv"
OUT_CSV.parent.mkdir(parents=True, exist_ok=True)
ENV = os.environ.copy()
ENV.setdefault("DISPLAY", ":1")


def find_win(dpy, pattern: str, existing: set, timeout_s=15.0):
    root = dpy.screen().root
    t0 = time.monotonic()
    while time.monotonic() - t0 < timeout_s:
        try:
            q = root.query_tree()
            stack = list(q.children)
            while stack:
                w = stack.pop()
                try:
                    name = (w.get_wm_name() or "")
                    cls = w.get_wm_class() or ("", "")
                    tag = f"{name} {cls[0]} {cls[1]}".lower()
                    if pattern in tag and w.id not in existing:
                        attrs = w.get_attributes()
                        geom = w.get_geometry()
                        if attrs.map_state == X.IsViewable and geom.width >= 800 and geom.height >= 500:
                            return w, geom.width, geom.height
                    stack.extend(w.query_tree().children)
                except Exception:
                    pass
        except Exception:
            pass
        time.sleep(0.05)
    return None, 0, 0


def existing_ids(dpy, pattern: str):
    out = set()
    try:
        stack = list(dpy.screen().root.query_tree().children)
        while stack:
            w = stack.pop()
            try:
                name = (w.get_wm_name() or "")
                cls = w.get_wm_class() or ("", "")
                if pattern in f"{name} {cls[0]} {cls[1]}".lower():
                    out.add(w.id)
                stack.extend(w.query_tree().children)
            except Exception:
                pass
    except Exception:
        pass
    return out


def make_rviz(path: Path, topic: str):
    path.write_text(f"""Panels: []
Visualization Manager:
  Class: ""
  Displays:
    - Alpha: 1
      Autocompute Intensity Bounds: true
      Channel Name: intensity
      Class: rviz_default_plugins/PointCloud2
      Color Transformer: Intensity
      Decay Time: 0
      Enabled: true
      Name: PointCloud2
      Position Transformer: XYZ
      Selectable: false
      Size (Pixels): 4
      Style: Points
      Topic:
        Depth: 5
        Durability Policy: Volatile
        History Policy: Keep Last
        Reliability Policy: Reliable
        Value: {topic}
      Use Fixed Frame: true
      Use rainbow: true
      Value: true
  Global Options:
    Background Color: 19; 22; 27
    Fixed Frame: map
    Frame Rate: 60
  Tools:
    - Class: rviz_default_plugins/MoveCamera
  Views:
    Current:
      Class: rviz_default_plugins/Orbit
      Distance: 28
      Focal Point: {{X: 0, Y: 0, Z: 2}}
      Pitch: 0.35
      Yaw: 0.0
Window Geometry:
  Height: 720
  Width: 1280
""")


def capture_freshness(dpy, target: str, dur_s: float = 10.0, rate_hz: float = 10.0, points: int = 100_000):
    topic = f"/p37_fresh_{target}"
    pub = subprocess.Popen(
        [str(PUB), "--topic", topic, "--points", str(points), "--rate", str(rate_hz),
         "--reliable", "--static-tf", "--visual-beacon", "--duration", str(int(dur_s + 20))],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=ENV,
    )
    time.sleep(0.8)
    pat = "rviz" if target == "rviz2" else "bamboviz"
    ex = existing_ids(dpy, pat)
    if target == "bamboviz_event":
        app = subprocess.Popen(
            [str(APP), "--event-driven", "--ros-topic", topic, "--fixed-frame", "map",
             "--qos", "reliable", "--width", "1280", "--height", "720", "--exact-size",
             "--collapse-sidebar", "--color-mode", "intensity", "--visual-beacon"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=ENV,
        )
    elif target == "bamboviz_fixed":
        app = subprocess.Popen(
            [str(APP), "--fixed-rate", "--render-hz", "60", "--ros-topic", topic, "--fixed-frame", "map",
             "--qos", "reliable", "--width", "1280", "--height", "720", "--exact-size",
             "--collapse-sidebar", "--color-mode", "intensity", "--visual-beacon"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=ENV,
        )
    else:
        cfg = Path("/tmp/p37_fresh.rviz")
        make_rviz(cfg, topic)
        app = subprocess.Popen(["rviz2", "-d", str(cfg)],
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=ENV)

    try:
        if target == "rviz2":
            time.sleep(2.5)  # allow RViz2 splash screen to close before finding main window
        win, w, h = find_win(dpy, pat, ex, timeout_s=15.0)
        if win is None:
            return {"target": target, "input_hz": rate_hz, "points": points, "captures": 0,
                    "duration_s": 0.0, "capture_hz": 0.0, "transitions": 0, "observed_update_hz": 0.0,
                    "notes": "window_not_found"}
        time.sleep(3.0)  # settle

        # Crop center region where points & beacon live (160x160 for fast Xlib read)
        cw = min(240, w)
        ch = min(200, h)
        cx = max(0, (w - cw) // 2)
        cy = max(0, (h - ch) // 2)
        prev_arr = None
        transitions = 0
        transition_times = []
        captures = 0
        t0 = time.monotonic()
        while time.monotonic() - t0 < dur_s:
            try:
                raw = win.get_image(cx, cy, cw, ch, X.ZPixmap, 0xFFFFFFFF)
            except Exception:
                # Re-lookup main window once in case a transient window closed
                win, w, h = find_win(dpy, pat, ex, timeout_s=5.0)
                if win is None:
                    break
                cw = min(240, w)
                ch = min(200, h)
                cx = max(0, (w - cw) // 2)
                cy = max(0, (h - ch) // 2)
                continue
            arr = np.frombuffer(raw.data, dtype=np.uint8)
            if prev_arr is not None:
                diff = float(np.mean(np.abs(arr.astype(np.int16) - prev_arr.astype(np.int16))))
                # High-contrast threshold ignores minor compression/noise
                thresh = 25.0 if target != "rviz2" else 0.15
                if diff > thresh:
                    transitions += 1
                    transition_times.append(time.monotonic() - t0)
            prev_arr = arr
            captures += 1
            time.sleep(0.020)  # target ~35-50 Hz capture
        dt = time.monotonic() - t0
        cap_hz = captures / dt
        upd_hz = transitions / dt
        gaps = np.diff(transition_times) * 1000.0 if len(transition_times) >= 2 else np.array([])
        med_gap = float(np.median(gaps)) if gaps.size else 0.0
        max_gap = float(np.max(gaps)) if gaps.size else 0.0
        return {
            "target": target,
            "input_hz": rate_hz,
            "points": points,
            "captures": captures,
            "duration_s": round(dt, 2),
            "capture_hz": round(cap_hz, 2),
            "transitions": transitions,
            "observed_update_hz": round(upd_hz, 2),
            "median_gap_ms": round(med_gap, 1),
            "max_gap_ms": round(max_gap, 1),
            "notes": "viewport_bg_toggle" if target != "rviz2" else "beacon_cluster_diff",
        }
    finally:
        for p in (app, pub):
            try:
                p.send_signal(signal.SIGTERM)
                p.wait(timeout=3)
            except Exception:
                try:
                    p.kill()
                    p.wait(timeout=2)
                except Exception:
                    pass


def main():
    dpy = display.Display()
    rows = []
    for tgt in ("bamboviz_event", "bamboviz_fixed", "rviz2"):
        print(f"=== Xlib Visual Freshness: {tgt} (10 Hz, 100K pts, 10 s) ===", flush=True)
        r = capture_freshness(dpy, tgt, dur_s=10.0, rate_hz=10.0, points=100_000)
        rows.append(r)
        print(f"  -> caps={r['captures']} ({r['capture_hz']} Hz) transitions={r['transitions']} ({r['observed_update_hz']} Hz) med_gap={r.get('median_gap_ms',0)}ms", flush=True)

    fields = ["target", "input_hz", "points", "captures", "duration_s", "capture_hz",
              "transitions", "observed_update_hz", "median_gap_ms", "max_gap_ms", "notes"]
    with open(OUT_CSV, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=fields)
        w.writeheader()
        w.writerows(rows)
    print(f"Saved -> {OUT_CSV}")


if __name__ == "__main__":
    main()

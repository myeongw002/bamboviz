#!/usr/bin/env python3
"""Phase 3.7-D Controlled & Practical Benchmark Suite with Strict Validity Gate.

Runs D0-D8 + Stress S1-S2 with:
  - >= 5 s warm-up AFTER ready-file / ROS 2 subscription discovery
  - >= 30 s actual measurement window (monotonic clock)
  - n = 5 independent repetitions with rotating execution order
  - Full Validity Gate: VALID, VALID_WITH_DROPS, INVALID_SETUP, INVALID_MEASUREMENT, CRASHED, TIMEOUT
  - Invalid runs preserved separately in invalid_runs.csv (never silently dropped)
  - Resumable via progress.json + existing CSV row check
"""

import argparse
import csv
import json
import os
import signal
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
APP = ROOT / "build" / "bamboviz_app"
PUB = ROOT / "build" / "bamboviz_test_publisher"
KITTI_PUB = ROOT / "build" / "bamboviz_kitti_publisher"
KITTI_ROOT = Path(os.environ.get("KITTI_ROOT", "")) if os.environ.get("KITTI_ROOT") else None

OUT_DIR = ROOT / "results" / "phase_3_7" / "benchmarks"
LOG_DIR = OUT_DIR / "logs"
LAT_DIR = OUT_DIR / "latency"
PROG_FILE = ROOT / "results" / "phase_3_7" / "progress.json"
OUT_DIR.mkdir(parents=True, exist_ok=True)
LOG_DIR.mkdir(parents=True, exist_ok=True)
LAT_DIR.mkdir(parents=True, exist_ok=True)

ENV = os.environ.copy()
ENV.setdefault("DISPLAY", ":1")
ENV["PYTHONUNBUFFERED"] = "1"
CLK_TCK = os.sysconf("SC_CLK_TCK")


def make_rviz_cfg(path: Path, topic: str, frame_rate: int, durability: str = "Volatile"):
    pc_enabled = "true" if topic else "false"
    topic_val = topic if topic else "/points_unused"
    cfg = f"""Panels: []
Visualization Manager:
  Class: ""
  Displays:
    - Alpha: 0.5
      Cell Size: 1
      Class: rviz_default_plugins/Grid
      Color: 120; 120; 120
      Enabled: true
      Line Style:
        Line Width: 0.03
        Value: Lines
      Name: Grid
      Plane: XY
      Plane Cell Count: 40
      Reference Frame: <Fixed Frame>
      Value: true
    - Alpha: 1
      Autocompute Intensity Bounds: true
      Autocompute Value Bounds:
        Max Value: 4
        Min Value: -2
        Value: true
      Axis: Z
      Channel Name: intensity
      Class: rviz_default_plugins/PointCloud2
      Color Transformer: Intensity
      Decay Time: 0
      Enabled: {pc_enabled}
      Name: PointCloud2
      Position Transformer: XYZ
      Selectable: false
      Size (Pixels): 1
      Size (m): 0.02
      Style: Points
      Topic:
        Depth: 5
        Durability Policy: {durability}
        History Policy: Keep Last
        Reliability Policy: Reliable
        Value: {topic_val}
      Use Fixed Frame: true
      Use rainbow: true
      Value: {pc_enabled}
  Global Options:
    Background Color: 19; 22; 27
    Fixed Frame: map
    Frame Rate: {frame_rate}
  Tools:
    - Class: rviz_default_plugins/MoveCamera
  Views:
    Current:
      Class: rviz_default_plugins/Orbit
      Distance: 28
      Focal Point:
        X: 0
        Y: 0
        Z: 0.5
      Pitch: 0.5236
      Yaw: -0.7854
Window Geometry:
  Height: 720
  Width: 1280
  X: 100
  Y: 100
"""
    path.write_text(cfg)


def proc_cpu_ticks(pid: int) -> int:
    try:
        parts = Path(f"/proc/{pid}/stat").read_text().split(")")[1].split()
        return int(parts[11]) + int(parts[12])
    except Exception:
        return 0


def proc_mem(pid: int):
    rss = pss = pdirty = peak = 0.0
    try:
        for line in Path(f"/proc/{pid}/status").read_text().splitlines():
            if line.startswith("VmRSS:"):
                rss = float(line.split()[1]) / 1024.0
            elif line.startswith("VmHWM:"):
                peak = float(line.split()[1]) / 1024.0
    except Exception:
        pass
    try:
        for line in Path(f"/proc/{pid}/smaps_rollup").read_text().splitlines():
            if line.startswith("Pss:"):
                pss = float(line.split()[1]) / 1024.0
            elif line.startswith("Private_Dirty:"):
                pdirty = float(line.split()[1]) / 1024.0
    except Exception:
        pass
    return rss, pss, pdirty, peak


def gpu_stats(pid: int):
    gpu_u = -1
    sys_vram = -1
    proc_vram = "N/A"
    try:
        out = subprocess.check_output(
            ["nvidia-smi", "--query-gpu=utilization.gpu,memory.used", "--format=csv,noheader,nounits"],
            text=True, timeout=3,
        ).strip().splitlines()[0]
        parts = [p.strip() for p in out.split(",")]
        gpu_u = int(parts[0])
        sys_vram = int(parts[1])
    except Exception:
        pass
    try:
        out = subprocess.check_output(
            ["nvidia-smi", "--query-compute-apps=pid,used_memory", "--format=csv,noheader,nounits"],
            text=True, timeout=3,
        )
        for line in out.splitlines():
            ps = [p.strip() for p in line.split(",")]
            if len(ps) >= 2 and ps[0] == str(pid):
                proc_vram = ps[1]
                break
    except Exception:
        pass
    return gpu_u, sys_vram, proc_vram


def find_new_window(pattern: str, existing: set, timeout_s: float = 15.0):
    t0 = time.monotonic()
    while time.monotonic() - t0 < timeout_s:
        try:
            out = subprocess.check_output(["xwininfo", "-root", "-tree"], text=True, stderr=subprocess.DEVNULL)
            for line in out.splitlines():
                if pattern.lower() in line.lower():
                    toks = line.strip().split()
                    if toks and toks[0].startswith("0x") and toks[0] not in existing:
                        wid = toks[0]
                        info = subprocess.check_output(["xwininfo", "-id", wid], text=True, stderr=subprocess.DEVNULL)
                        if "Map State: IsViewable" in info:
                            w = h = 0
                            for il in info.splitlines():
                                if il.strip().startswith("Width:"):
                                    w = int(il.split()[1])
                                elif il.strip().startswith("Height:"):
                                    h = int(il.split()[1])
                            # Ignore RViz2 splash screen and tiny helper windows
                            if w >= 800 and h >= 500:
                                return wid, f"{w}x{h}"
        except Exception:
            pass
        time.sleep(0.05)
    return None, "0x0"


def existing_windows(pattern: str) -> set:
    s = set()
    try:
        out = subprocess.check_output(["xwininfo", "-root", "-tree"], text=True, stderr=subprocess.DEVNULL)
        for line in out.splitlines():
            if pattern.lower() in line.lower():
                toks = line.strip().split()
                if toks and toks[0].startswith("0x"):
                    s.add(toks[0])
    except Exception:
        pass
    return s


def read_kv(path: Path):
    d = {}
    if not path.exists():
        return d
    for line in path.read_text().splitlines():
        if "=" in line:
            k, v = line.split("=", 1)
            d[k.strip()] = v.strip()
    return d


def read_last_stats(path: Path):
    if not path.exists():
        return None
    try:
        with open(path, newline="") as f:
            rows = list(csv.DictReader(f))
        return rows[-1] if rows else None
    except Exception:
        return None


def read_latency(path: Path):
    d = {}
    if not path.exists():
        return d
    try:
        with open(path, newline="") as f:
            for r in csv.DictReader(f):
                d[r["metric"]] = r
    except Exception:
        pass
    return d


def stop_proc(p: subprocess.Popen, timeout=4.0):
    if p is None or p.poll() is not None:
        return
    try:
        p.send_signal(signal.SIGTERM)
        p.wait(timeout=timeout)
    except Exception:
        try:
            p.kill()
            p.wait(timeout=2.0)
        except Exception:
            pass


def update_progress(suite: str, done: int, total: int, last_label: str):
    data = {}
    if PROG_FILE.exists():
        try:
            data = json.loads(PROG_FILE.read_text())
        except Exception:
            pass
    data["current_phase"] = f"benchmark:{suite}"
    data.setdefault("benchmarks", {})[suite] = {
        "done": done,
        "total": total,
        "last": last_label,
        "updated_at": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
    }
    data["updated_at"] = time.strftime("%Y-%m-%dT%H:%M:%S%z")
    PROG_FILE.write_text(json.dumps(data, indent=2))


def count_pub_incompatible(pub_log: Path) -> int:
    if not pub_log or not pub_log.exists():
        return 0
    try:
        return pub_log.read_text(errors="ignore").count("incompatible QoS")
    except Exception:
        return 0


def wait_ros_sub(rclpy_node, topic: str, timeout_s: float = 12.0) -> bool:
    import rclpy
    t0 = time.monotonic()
    while time.monotonic() - t0 < timeout_s:
        rclpy.spin_once(rclpy_node, timeout_sec=0.05)
        if rclpy_node.count_subscribers(topic) >= 1:
            return True
    return False


CSV_FIELDS = [
    "suite", "scenario", "target", "run", "validity", "invalid_reason",
    "actual_duration_s", "startup_win_ms", "startup_ready_ms", "viewport", "adapter",
    "expected_points", "actual_points", "input_rate_hz", "qos_incompatible",
    "cpu_pct", "pub_cpu_pct", "combined_cpu_pct", "cpu_ms_per_msg",
    "rss_mb", "pss_mb", "private_dirty_mb", "peak_rss_mb",
    "sys_gpu_pct", "sys_vram_mb", "proc_vram_mb",
    "fps", "rendered_frames_d", "rx_d", "raw_repl_d", "snap_repl_d",
    "gpu_committed_d", "unique_encoded_d", "unique_submitted_d", "gpu_completed_d",
    "tf_rejected_d", "busy_skips_d", "alloc_fail_d", "validation_errors",
    "encode_ms_last", "upload_ms_last",
    "wakeup_med_ms", "cb_proc_med_ms", "cb_upload_med_ms",
    "cb_encode_med_ms", "cb_submit_med_ms", "cb_submit_p95_ms", "cb_submit_p99_ms",
    "cb_gpu_done_med_ms", "longest_stale_ms",
]


def load_done_keys(csv_path: Path):
    done = set()
    if not csv_path.exists():
        return done
    with open(csv_path, newline="") as f:
        for r in csv.DictReader(f):
            if r.get("validity") in ("VALID", "VALID_WITH_DROPS"):
                done.add((r["scenario"], r["target"], int(r["run"])))
    return done


def append_csv(csv_path: Path, row: dict):
    exists = csv_path.exists()
    with open(csv_path, "a", newline="") as f:
        w = csv.DictWriter(f, fieldnames=CSV_FIELDS)
        if not exists:
            w.writeheader()
        w.writerow(row)


def run_one(suite, scen, target, run_idx, warmup_s, dur_s, pub_proc, pub_log, rclpy_node):
    name = scen["name"]
    topic = scen["topic"]
    is_static_synth = (scen["mode"] == "static_idle")
    is_once = (scen["mode"] == "static_once")
    is_orbit = scen.get("orbit", False)
    durability = "Transient Local" if is_once else "Volatile"
    qos_cli = "transient" if is_once else "reliable"

    tag = f"{suite}_{name}_{target}_r{run_idx}"
    stats_csv = LOG_DIR / f"{tag}_stats.csv"
    lat_csv = LAT_DIR / f"{tag}_latency.csv"
    ready_file = LOG_DIR / f"{tag}.ready"
    app_log = LOG_DIR / f"{tag}.log"
    for p in (stats_csv, lat_csv, ready_file, app_log):
        p.unlink(missing_ok=True)

    is_bambo = target.startswith("bamboviz")
    pattern = "bamboviz" if is_bambo else "rviz"
    existing = existing_windows(pattern)

    if is_bambo:
        mode_flag = "--event-driven" if target == "bamboviz_event" else "--fixed-rate"
        cmd = [
            str(APP), mode_flag, "--render-hz", "60",
            "--width", "1280", "--height", "720", "--exact-size",
            "--collapse-sidebar", "--grid", "1", "--axes", "0",
            "--color-mode", "intensity",
            "--stats-log", str(stats_csv), "--stats-interval", "0.5",
            "--latency-log", str(lat_csv),
            "--ready-file", str(ready_file),
        ]
        if is_static_synth:
            cmd += ["--points", "0"]
        else:
            cmd += ["--ros-topic", topic, "--fixed-frame", "map", "--qos", qos_cli]
        if is_orbit:
            cmd += ["--orbit"]
    else:
        cfg_path = LOG_DIR / f"{tag}.rviz"
        make_rviz_cfg(cfg_path, "" if is_static_synth else topic, 60, durability)
        cmd = ["rviz2", "-d", str(cfg_path)]

    row = {k: "" for k in CSV_FIELDS}
    row.update({
        "suite": suite, "scenario": name, "target": target, "run": run_idx,
        "validity": "INVALID_SETUP", "invalid_reason": "",
        "expected_points": scen["points"], "input_rate_hz": scen["rate"],
        "qos_incompatible": 0, "proc_vram_mb": "N/A",
    })

    log_f = open(app_log, "w")
    t_launch = time.monotonic()
    app = subprocess.Popen(cmd, stdout=log_f, stderr=subprocess.STDOUT, env=ENV)
    try:
        # 1. Wait for window visible
        wid, win_vp = find_new_window(pattern, existing, timeout_s=15.0)
        t_win = time.monotonic()
        row["startup_win_ms"] = round((t_win - t_launch) * 1000.0, 1)
        if wid is None:
            row["validity"] = "CRASHED" if app.poll() is not None else "TIMEOUT"
            row["invalid_reason"] = "window_not_visible"
            return row

        # 2. Ready gate (before warm-up!)
        if is_bambo:
            t_r = time.monotonic()
            rd = {}
            while time.monotonic() - t_r < 20.0:
                if app.poll() is not None:
                    row["validity"] = "CRASHED"
                    row["invalid_reason"] = "exited_before_ready"
                    return row
                rd = read_kv(ready_file)
                if rd.get("status") == "READY":
                    break
                time.sleep(0.05)
            if rd.get("status") != "READY":
                row["validity"] = "TIMEOUT"
                row["invalid_reason"] = "ready_file_timeout"
                return row
            row["startup_ready_ms"] = round((time.monotonic() - t_launch) * 1000.0, 1)
            row["viewport"] = rd.get("viewport", win_vp)
            row["adapter"] = rd.get("adapter", "")
            row["actual_points"] = int(rd.get("points", "0") or 0)
            if any(sw in row["adapter"].lower() for sw in ("llvmpipe", "swiftshader", "softpipe")):
                row["validity"] = "INVALID_SETUP"
                row["invalid_reason"] = f"software_gpu:{row['adapter']}"
                return row
            if row["viewport"] in ("", "0x0"):
                row["validity"] = "INVALID_SETUP"
                row["invalid_reason"] = "viewport_0x0"
                return row
            if not is_static_synth and row["actual_points"] <= 0:
                row["validity"] = "INVALID_SETUP"
                row["invalid_reason"] = "ready_with_zero_points"
                return row
        else:
            row["viewport"] = win_vp
            row["adapter"] = "Hardware_GPU_External"
            if not is_static_synth:
                if not wait_ros_sub(rclpy_node, topic, timeout_s=15.0):
                    row["validity"] = "INVALID_SETUP"
                    row["invalid_reason"] = "rviz2_sub_not_discovered"
                    return row
            row["startup_ready_ms"] = round((time.monotonic() - t_launch) * 1000.0, 1)
            row["actual_points"] = scen["points"]

        # 3. Check publisher alive before warm-up
        if pub_proc is not None and pub_proc.poll() is not None:
            row["validity"] = "INVALID_SETUP"
            row["invalid_reason"] = "publisher_dead_before_warmup"
            return row

        # 4. Warm-up (excluded from measurement)
        time.sleep(warmup_s)
        if app.poll() is not None:
            row["validity"] = "CRASHED"
            row["invalid_reason"] = "crashed_during_warmup"
            return row

        # 5. Measurement window (common monotonic clock)
        s0 = read_last_stats(stats_csv) if is_bambo else None
        c0 = proc_cpu_ticks(app.pid)
        pc0 = proc_cpu_ticks(pub_proc.pid) if pub_proc else 0
        t0 = time.monotonic()

        time.sleep(dur_s)

        t1 = time.monotonic()
        c1 = proc_cpu_ticks(app.pid)
        pc1 = proc_cpu_ticks(pub_proc.pid) if pub_proc else 0
        dt = t1 - t0
        row["actual_duration_s"] = round(dt, 3)

        if app.poll() is not None:
            row["validity"] = "CRASHED"
            row["invalid_reason"] = "crashed_during_measure"
            return row
        if pub_proc is not None and pub_proc.poll() is not None:
            row["validity"] = "INVALID_SETUP"
            row["invalid_reason"] = "publisher_died_during_measure"
            return row

        rss, pss, pdirty, peak = proc_mem(app.pid)
        gpu_u, sys_vram, proc_vram = gpu_stats(app.pid)
        row["rss_mb"] = round(rss, 1)
        row["pss_mb"] = round(pss, 1)
        row["private_dirty_mb"] = round(pdirty, 1)
        row["peak_rss_mb"] = round(peak, 1)
        row["sys_gpu_pct"] = gpu_u
        row["sys_vram_mb"] = sys_vram
        row["proc_vram_mb"] = proc_vram

        cpu_pct = 100.0 * ((c1 - c0) / CLK_TCK) / dt
        pub_cpu = (100.0 * ((pc1 - pc0) / CLK_TCK) / dt) if pub_proc else 0.0
        row["cpu_pct"] = round(cpu_pct, 2)
        row["pub_cpu_pct"] = round(pub_cpu, 2)
        row["combined_cpu_pct"] = round(cpu_pct + pub_cpu, 2)

        # Wait briefly for final stats row (bamboviz writes every 0.5s) & flush latency CSV on SIGTERM
        if is_bambo:
            time.sleep(0.65)
            s1 = read_last_stats(stats_csv)
            stop_proc(app)
            app = None
            lat = read_latency(lat_csv)
            if s0 and s1:
                el_dt = float(s1["elapsed_s"]) - float(s0["elapsed_s"])
                rf_d = int(s1["rendered_frames"]) - int(s0["rendered_frames"])
                rx_d = int(s1["rx_count"]) - int(s0["rx_count"])
                rr_d = int(s1["raw_replaced"]) - int(s0["raw_replaced"])
                sr_d = int(s1["snap_replaced"]) - int(s0["snap_replaced"])
                gc_d = int(s1["gpu_committed"]) - int(s0["gpu_committed"])
                ue_d = int(s1["unique_encoded"]) - int(s0["unique_encoded"])
                us_d = int(s1["unique_submitted"]) - int(s0["unique_submitted"])
                gd_d = int(s1["gpu_completed"]) - int(s0["gpu_completed"])
                tr_d = int(s1["tf_rejected"]) - int(s0["tf_rejected"])
                bs_d = int(s1["busy_skips"]) - int(s0["busy_skips"])
                af_d = int(s1["alloc_failures"]) - int(s0["alloc_failures"])
                verr = int(s1["validation_errors"])

                row["fps"] = round(rf_d / max(el_dt, 1e-3), 2)
                row["rendered_frames_d"] = rf_d
                row["rx_d"] = rx_d
                row["raw_repl_d"] = rr_d
                row["snap_repl_d"] = sr_d
                row["gpu_committed_d"] = gc_d
                row["unique_encoded_d"] = ue_d
                row["unique_submitted_d"] = us_d
                row["gpu_completed_d"] = gd_d
                row["tf_rejected_d"] = tr_d
                row["busy_skips_d"] = bs_d
                row["alloc_fail_d"] = af_d
                row["validation_errors"] = verr
                row["actual_points"] = int(s1["points"])
                row["encode_ms_last"] = round(float(s1["encode_ms"]), 4)
                row["upload_ms_last"] = round(float(s1["upload_ms"]), 4)
                if rx_d > 0:
                    row["cpu_ms_per_msg"] = round((cpu_pct / 100.0) * dt * 1000.0 / rx_d, 3)

            def lm(m, k="median_ms"):
                return f"{float(lat[m][k]):.3f}" if (m in lat and int(lat[m]["count"]) > 0) else "N/A"
            row["wakeup_med_ms"] = lm("wakeup_ms")
            row["cb_proc_med_ms"] = lm("cb_to_proc_ms")
            row["cb_upload_med_ms"] = lm("cb_to_upload_ms")
            row["cb_encode_med_ms"] = lm("cb_to_encode_ms")
            row["cb_submit_med_ms"] = lm("cb_to_submit_ms")
            row["cb_submit_p95_ms"] = lm("cb_to_submit_ms", "p95_ms")
            row["cb_submit_p99_ms"] = lm("cb_to_submit_ms", "p99_ms")
            row["cb_gpu_done_med_ms"] = lm("cb_to_gpu_done_ms")
            row["longest_stale_ms"] = lm("inter_submit_ms", "max_ms")
        else:
            row["fps"] = "N/A"
            for col in ("rendered_frames_d", "rx_d", "raw_repl_d", "snap_repl_d",
                        "gpu_committed_d", "unique_encoded_d", "unique_submitted_d",
                        "gpu_completed_d", "tf_rejected_d", "busy_skips_d", "alloc_fail_d",
                        "validation_errors", "cpu_ms_per_msg", "encode_ms_last", "upload_ms_last",
                        "wakeup_med_ms", "cb_proc_med_ms", "cb_upload_med_ms",
                        "cb_encode_med_ms", "cb_submit_med_ms", "cb_submit_p95_ms",
                        "cb_submit_p99_ms", "cb_gpu_done_med_ms", "longest_stale_ms"):
                row[col] = "N/A"

        incomp = count_pub_incompatible(pub_log)
        row["qos_incompatible"] = incomp

        # 6. Validity Gate evaluation
        if incomp > 0:
            row["validity"] = "INVALID_SETUP"
            row["invalid_reason"] = f"qos_incompatible={incomp}"
        elif dt < dur_s - 1.0:
            row["validity"] = "INVALID_MEASUREMENT"
            row["invalid_reason"] = f"short_duration={dt:.2f}"
        elif is_bambo and (not s0 or not s1):
            row["validity"] = "INVALID_MEASUREMENT"
            row["invalid_reason"] = "missing_stats_rows"
        elif is_bambo and int(row["validation_errors"]) > 0:
            row["validity"] = "INVALID_MEASUREMENT"
            row["invalid_reason"] = f"validation_errors={row['validation_errors']}"
        elif is_bambo and (not is_static_synth and not is_once) and int(row["rx_d"]) == 0:
            row["validity"] = "INVALID_SETUP"
            row["invalid_reason"] = "zero_messages_received"
        elif is_bambo and (
            int(row["tf_rejected_d"]) > 0
            or int(row["busy_skips_d"]) > 0
            or int(row["raw_repl_d"]) > 0
            or int(row["snap_repl_d"]) > 0
            or int(row["alloc_fail_d"]) > 0
        ):
            row["validity"] = "VALID_WITH_DROPS"
            row["invalid_reason"] = (
                f"tf_rej={row['tf_rejected_d']},busy={row['busy_skips_d']},"
                f"raw_r={row['raw_repl_d']},snap_r={row['snap_repl_d']}"
            )
        else:
            row["validity"] = "VALID"
            row["invalid_reason"] = ""
        return row
    finally:
        stop_proc(app)
        log_f.close()


def start_publisher(scen: dict, total_dur: int, pub_log: Path):
    mode = scen["mode"]
    if mode == "static_idle":
        return None
    if mode == "static_once":
        cmd = [
            str(PUB), "--topic", scen["topic"], "--points", str(scen["points"]),
            "--once", "--static-tf", "--duration", str(total_dur),
        ]
    elif mode == "kitti07":
        if KITTI_ROOT is None or not (KITTI_ROOT / "data_odometry_velodyne" / "sequences" / "07" / "velodyne").is_dir():
            raise RuntimeError("Set KITTI_ROOT environment variable to a valid KITTI Odometry directory.")
        cmd = [
            str(KITTI_PUB), "--kitti-root", str(KITTI_ROOT), "--sequence", "07",
            "--topic", scen["topic"], "--speed", "1.0", "--loop", "--duration", str(total_dur),
        ]
    else:
        cmd = [
            str(PUB), "--topic", scen["topic"], "--points", str(scen["points"]),
            "--rate", str(scen["rate"]), "--mode", "preallocated",
            "--reliable", "--static-tf", "--duration", str(total_dur),
        ]
    pf = open(pub_log, "w")
    p = subprocess.Popen(cmd, stdout=pf, stderr=subprocess.STDOUT, env=ENV)
    time.sleep(1.5)
    return p


def build_suites():
    main_scenarios = [
        {"name": "D0_Idle", "mode": "static_idle", "topic": "", "points": 0, "rate": 0,
         "targets": ["bamboviz_event", "bamboviz_fixed", "rviz2_60hz"]},
        {"name": "D1_Static_1M", "mode": "static_once", "topic": "/p37_static_1m", "points": 1_000_000, "rate": 0,
         "targets": ["bamboviz_event", "bamboviz_fixed", "rviz2_60hz"]},
        {"name": "D2_Dyn_100K_10Hz", "mode": "dynamic", "topic": "/p37_dyn_100k", "points": 100_000, "rate": 10,
         "targets": ["bamboviz_event", "bamboviz_fixed", "rviz2_60hz"]},
        {"name": "D3_Dyn_500K_10Hz", "mode": "dynamic", "topic": "/p37_dyn_500k", "points": 500_000, "rate": 10,
         "targets": ["bamboviz_event", "bamboviz_fixed", "rviz2_60hz"]},
        {"name": "D4_Dyn_1M_10Hz", "mode": "dynamic", "topic": "/p37_dyn_1m_10", "points": 1_000_000, "rate": 10,
         "targets": ["bamboviz_event", "bamboviz_fixed", "rviz2_60hz"]},
        {"name": "D5_Dyn_1M_30Hz", "mode": "dynamic", "topic": "/p37_dyn_1m_30", "points": 1_000_000, "rate": 30,
         "targets": ["bamboviz_event", "bamboviz_fixed", "rviz2_60hz"]},
        {"name": "D6_KITTI_07", "mode": "kitti07", "topic": "/p37_kitti_07", "points": 120_000, "rate": 10,
         "targets": ["bamboviz_event", "bamboviz_fixed", "rviz2_60hz"]},
    ]
    cam_scenarios = [
        {"name": "D7_CamMotion_1M_Static", "mode": "static_once", "topic": "/p37_cam_static",
         "points": 1_000_000, "rate": 0, "orbit": True,
         "targets": ["bamboviz_event", "bamboviz_fixed"]},
        {"name": "D8_CamMotion_1M_10Hz", "mode": "dynamic", "topic": "/p37_cam_10hz",
         "points": 1_000_000, "rate": 10, "orbit": True,
         "targets": ["bamboviz_event", "bamboviz_fixed"]},
    ]
    stress_scenarios = [
        {"name": "S1_Static_5M", "mode": "static_once", "topic": "/p37_stress_5m",
         "points": 5_000_000, "rate": 0,
         "targets": ["bamboviz_event", "bamboviz_fixed"]},
        {"name": "S2_Dyn_2M_30Hz", "mode": "dynamic", "topic": "/p37_stress_2m_30",
         "points": 2_000_000, "rate": 30,
         "targets": ["bamboviz_event", "bamboviz_fixed"]},
    ]
    return {"main": main_scenarios, "camera": cam_scenarios, "stress": stress_scenarios}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--suite", choices=["main", "camera", "stress"], default="main")
    ap.add_argument("--repeats", type=int, default=5)
    ap.add_argument("--warmup", type=float, default=5.0)
    ap.add_argument("--duration", type=float, default=30.0)
    ap.add_argument("--only", type=str, default="")
    args = ap.parse_args()

    import rclpy
    rclpy.init()
    node = rclpy.create_node("p37_bench_monitor")

    suites = build_suites()
    scenarios = suites[args.suite]
    if args.only:
        names = set(args.only.split(","))
        scenarios = [s for s in scenarios if s["name"] in names]

    out_csv = OUT_DIR / ("final_benchmark.csv" if args.suite in ("main", "camera") else "stress_benchmark.csv")
    inv_csv = OUT_DIR / "invalid_runs.csv"
    done_keys = load_done_keys(out_csv)

    total_cells = sum(len(s["targets"]) * args.repeats for s in scenarios)
    completed = 0

    try:
        for scen in scenarios:
            targets = scen["targets"]
            needed = [(r, targets[(k + r) % len(targets)])
                      for r in range(1, args.repeats + 1)
                      for k in range(len(targets))
                      if (scen["name"], targets[(k + r) % len(targets)], r) not in done_keys]
            already = len(targets) * args.repeats - len(needed)
            completed += already
            if not needed:
                print(f"[SKIP] {scen['name']} already complete ({already} rows).", flush=True)
                continue

            pub_log = LOG_DIR / f"pub_{args.suite}_{scen['name']}.log"
            est_dur = int(len(needed) * (args.warmup + args.duration + 12) + 120)
            pub = start_publisher(scen, est_dur, pub_log)
            try:
                for r, tgt in needed:
                    row = None
                    for attempt in range(1, 4):
                        row = run_one(args.suite, scen, tgt, r, args.warmup, args.duration, pub, pub_log, node)
                        if row["validity"] in ("VALID", "VALID_WITH_DROPS"):
                            break
                        append_csv(inv_csv, row)
                        print(f"  [RETRY {attempt}] {scen['name']} {tgt} r{r}: {row['validity']} ({row['invalid_reason']})", flush=True)
                        time.sleep(1.5)
                        if pub is not None and pub.poll() is not None:
                            pub = start_publisher(scen, est_dur, pub_log)

                    append_csv(out_csv, row)
                    completed += 1
                    label = f"{scen['name']}/{tgt}/r{r}:{row['validity']}"
                    update_progress(args.suite, completed, total_cells, label)
                    print(f"[{completed}/{total_cells}] {scen['name']} {tgt} r{r}: {row['validity']} | "
                          f"cpu={row['cpu_pct']}% rss={row['rss_mb']}MiB fps={row['fps']} "
                          f"rx={row['rx_d']} sub={row['unique_submitted_d']} tf_rej={row['tf_rejected_d']} "
                          f"cb2sub={row['cb_submit_med_ms']}ms", flush=True)
                    time.sleep(0.8)
            finally:
                stop_proc(pub)
    finally:
        node.destroy_node()
        rclpy.shutdown()

    print(f"=== Suite {args.suite} finished ({completed}/{total_cells}) -> {out_csv} ===", flush=True)


if __name__ == "__main__":
    main()

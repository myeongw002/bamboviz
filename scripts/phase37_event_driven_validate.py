#!/usr/bin/env python3
"""Phase 3.7-C Event-Driven Wake-Up, Fixed-Rate Pacing, and Counter Validation."""

import csv
import os
import signal
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
APP = ROOT / "build" / "bamboviz_app"
PUB = ROOT / "build" / "bamboviz_test_publisher"
OUT_DIR = ROOT / "results" / "phase_3_7" / "correctness"
OUT_DIR.mkdir(parents=True, exist_ok=True)
ENV = os.environ.copy()
ENV.setdefault("DISPLAY", ":1")
ENV["PYTHONUNBUFFERED"] = "1"


def read_last_stats(path: Path):
    if not path.exists():
        return None
    with open(path, newline="") as f:
        rows = list(csv.DictReader(f))
    return rows[-1] if rows else None


def read_all_stats(path: Path):
    if not path.exists():
        return []
    with open(path, newline="") as f:
        return list(csv.DictReader(f))


def read_latency_map(path: Path):
    if not path.exists():
        return {}
    out = {}
    with open(path, newline="") as f:
        for r in csv.DictReader(f):
            out[r["metric"]] = r
    return out


def read_ready(path: Path):
    if not path.exists():
        return {}
    d = {}
    for line in path.read_text().splitlines():
        if "=" in line:
            k, v = line.split("=", 1)
            d[k.strip()] = v.strip()
    return d


def wait_ready(path: Path, timeout_s=15.0):
    t0 = time.monotonic()
    while time.monotonic() - t0 < timeout_s:
        if path.exists():
            d = read_ready(path)
            if d.get("status") == "READY":
                return d
        time.sleep(0.05)
    return None


def proc_cpu_ticks(pid: int) -> int:
    try:
        parts = Path(f"/proc/{pid}/stat").read_text().split(")")[1].split()
        return int(parts[11]) + int(parts[12])
    except Exception:
        return 0


def stop_proc(p: subprocess.Popen, timeout=4.0):
    if p is None or p.poll() is not None:
        return
    try:
        p.send_signal(signal.SIGTERM)
        p.wait(timeout=timeout)
    except Exception:
        p.kill()
        p.wait()


def run_ros2_case(name, extra_app_args, pub_args, duration_s, pre_idle_s=0.0, restart_mid=False, burst=False):
    topic = f"/p37_val_{name}"
    stats_csv = OUT_DIR / f"{name}_stats.csv"
    lat_csv = OUT_DIR / f"{name}_latency.csv"
    ready_file = OUT_DIR / f"{name}.ready"
    log_file = OUT_DIR / f"{name}.log"
    for p in (stats_csv, lat_csv, ready_file, log_file):
        p.unlink(missing_ok=True)

    qos_cli = "transient" if ("--once" in pub_args) else "reliable"
    app_cmd = [
        str(APP),
        "--ros-topic", topic,
        "--qos", qos_cli,
        "--fixed-frame", "map",
        "--width", "1280", "--height", "720", "--exact-size",
        "--stats-log", str(stats_csv),
        "--stats-interval", "0.5",
        "--latency-log", str(lat_csv),
        "--ready-file", str(ready_file),
    ] + extra_app_args

    log_f = open(log_file, "w")
    app = subprocess.Popen(app_cmd, stdout=log_f, stderr=subprocess.STDOUT, env=ENV)
    pub = None
    clk_tck = os.sysconf("SC_CLK_TCK")
    result = {
        "scenario": name,
        "status": "FAIL",
        "duration_s": 0.0,
        "idle_delta_frames": 0,
        "cpu_pct": 0.0,
        "fps_measured": 0.0,
        "rx_count": 0,
        "gpu_committed": 0,
        "unique_encoded": 0,
        "unique_submitted": 0,
        "gpu_completed": 0,
        "tf_rejected": 0,
        "busy_skips": 0,
        "validation_errors": 0,
        "wakeup_med_ms": "",
        "cb_submit_med_ms": "",
        "cb_submit_p95_ms": "",
        "longest_stale_ms": "",
        "notes": "",
    }

    try:
        if pre_idle_s > 0.0:
            # Wait 2s for window & initial empty frame before measuring idle hold
            time.sleep(2.0)
            s0 = read_last_stats(stats_csv)
            f0 = int(s0["rendered_frames"]) if s0 else 0
            c0 = proc_cpu_ticks(app.pid)
            t_idle0 = time.monotonic()
            time.sleep(pre_idle_s)
            dt_idle = time.monotonic() - t_idle0
            c1 = proc_cpu_ticks(app.pid)
            s1 = read_last_stats(stats_csv)
            f1 = int(s1["rendered_frames"]) if s1 else 0
            result["idle_delta_frames"] = f1 - f0
            result["cpu_pct"] = round(100.0 * ((c1 - c0) / clk_tck) / dt_idle, 2)
            # Now publish a single message to prove no lost wake-up after 30s idle!
            t_pub = time.monotonic()
            pub = subprocess.Popen(
                [str(PUB), "--topic", topic, "--reliable", "--static-tf"] + pub_args,
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=ENV,
            )
            rd = wait_ready(ready_file, timeout_s=10.0)
            if rd is None:
                result["notes"] = "No ready file after 30s idle -> 1st message!"
                return result
            wake_total_ms = (time.monotonic() - t_pub) * 1000.0
            result["notes"] = f"post_30s_idle_ready_ms={wake_total_ms:.1f} (includes pub spawn)"
            time.sleep(1.5)
        elif burst:
            # Burst 20 messages quickly using a tiny inline rclpy publisher or ros2_test_publisher high rate
            time.sleep(1.5)
            pub = subprocess.Popen(
                [str(PUB), "--topic", topic, "--points", "200000", "--rate", "100",
                 "--reliable", "--static-tf", "--duration", "0.25"],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=ENV,
            )
            rd = wait_ready(ready_file, timeout_s=10.0)
            pub.wait(timeout=5.0)
            time.sleep(2.0)
            if rd is None:
                result["notes"] = "No ready file during burst"
                return result
        else:
            pub = subprocess.Popen(
                [str(PUB), "--topic", topic, "--reliable", "--static-tf"] + pub_args,
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=ENV,
            )
            rd = wait_ready(ready_file, timeout_s=15.0)
            if rd is None:
                result["notes"] = "Ready timeout"
                return result
            time.sleep(1.5)  # brief settle

            s_start = read_last_stats(stats_csv)
            t0 = time.monotonic()
            c0 = proc_cpu_ticks(app.pid)

            if restart_mid:
                time.sleep(duration_s * 0.35)
                stop_proc(pub)
                pub = None
                time.sleep(duration_s * 0.30)
                pub = subprocess.Popen(
                    [str(PUB), "--topic", topic, "--reliable", "--static-tf"] + pub_args,
                    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=ENV,
                )
                time.sleep(duration_s * 0.35)
            else:
                time.sleep(duration_s)

            t1 = time.monotonic()
            c1 = proc_cpu_ticks(app.pid)
            # Wait briefly so latest stats row lands
            time.sleep(0.6)
            s_end = read_last_stats(stats_csv)
            dt = t1 - t0
            result["duration_s"] = round(dt, 2)
            result["cpu_pct"] = round(100.0 * ((c1 - c0) / clk_tck) / dt, 2)
            if s_start and s_end:
                df = int(s_end["rendered_frames"]) - int(s_start["rendered_frames"])
                el_dt = max(1e-3, float(s_end["elapsed_s"]) - float(s_start["elapsed_s"]))
                result["fps_measured"] = round(df / el_dt, 2)
                result["idle_delta_frames"] = df

        stop_proc(app)
        app = None
        time.sleep(0.1)
        s_final = read_last_stats(stats_csv)
        if s_final:
            result["rx_count"] = int(s_final["rx_count"])
            result["gpu_committed"] = int(s_final["gpu_committed"])
            result["unique_encoded"] = int(s_final["unique_encoded"])
            result["unique_submitted"] = int(s_final["unique_submitted"])
            result["gpu_completed"] = int(s_final["gpu_completed"])
            result["tf_rejected"] = int(s_final["tf_rejected"])
            result["busy_skips"] = int(s_final["busy_skips"])
            result["validation_errors"] = int(s_final["validation_errors"])
        lat = read_latency_map(lat_csv)
        if "wakeup_ms" in lat and int(lat["wakeup_ms"]["count"]) > 0:
            result["wakeup_med_ms"] = f"{float(lat['wakeup_ms']['median_ms']):.2f}"
        if "cb_to_submit_ms" in lat and int(lat["cb_to_submit_ms"]["count"]) > 0:
            result["cb_submit_med_ms"] = f"{float(lat['cb_to_submit_ms']['median_ms']):.2f}"
            result["cb_submit_p95_ms"] = f"{float(lat['cb_to_submit_ms']['p95_ms']):.2f}"
        if "inter_submit_ms" in lat and int(lat["inter_submit_ms"]["count"]) > 0:
            result["longest_stale_ms"] = f"{float(lat['inter_submit_ms']['max_ms']):.1f}"

        ok = result["validation_errors"] == 0 and result["unique_submitted"] >= 1
        if name == "idle_30s_then_first":
            ok = ok and result["idle_delta_frames"] <= 2 and result["unique_submitted"] >= 1
        elif name == "static_single_msg":
            ok = ok and result["idle_delta_frames"] <= 2 and result["cpu_pct"] < 2.0
        elif name == "fixed_rate_60hz_pacing":
            ok = ok and (57.0 <= result["fps_measured"] <= 63.0)
        elif name == "pub_stop_restart":
            ok = ok and result["unique_submitted"] >= 20
        elif name == "burst_20msgs":
            ok = ok and result["rx_count"] >= 1 and result["unique_submitted"] >= 1
        result["status"] = "PASS" if ok else "CHECK"
        return result
    finally:
        stop_proc(pub)
        stop_proc(app)
        log_f.close()


def main():
    cases = [
        ("fixed_rate_60hz_pacing", ["--fixed-rate", "--render-hz", "60"],
         ["--points", "1000000", "--rate", "10"], 10.0, 0.0, False, False),
        ("idle_30s_then_first", ["--event-driven"],
         ["--points", "1000000", "--once"], 0.0, 30.0, False, False),
        ("static_single_msg", ["--event-driven"],
         ["--points", "1000000", "--once"], 10.0, 0.0, False, False),
        ("low_freq_1hz", ["--event-driven"],
         ["--points", "500000", "--rate", "1"], 10.0, 0.0, False, False),
        ("typical_10hz", ["--event-driven"],
         ["--points", "1000000", "--rate", "10"], 10.0, 0.0, False, False),
        ("high_freq_30hz", ["--event-driven"],
         ["--points", "1000000", "--rate", "30"], 10.0, 0.0, False, False),
        ("burst_20msgs", ["--event-driven"],
         [], 0.0, 0.0, False, True),
        ("pub_stop_restart", ["--event-driven"],
         ["--points", "500000", "--rate", "10"], 15.0, 0.0, True, False),
        ("cam_orbit_plus_10hz", ["--event-driven", "--orbit", "--render-hz", "60"],
         ["--points", "1000000", "--rate", "10"], 10.0, 0.0, False, False),
    ]

    rows = []
    out_csv = OUT_DIR / "event_driven_validation.csv"
    fields = [
        "scenario", "status", "duration_s", "idle_delta_frames", "cpu_pct", "fps_measured",
        "rx_count", "gpu_committed", "unique_encoded", "unique_submitted", "gpu_completed",
        "tf_rejected", "busy_skips", "validation_errors",
        "wakeup_med_ms", "cb_submit_med_ms", "cb_submit_p95_ms", "longest_stale_ms", "notes",
    ]
    for c in cases:
        print(f"=== Running {c[0]} ===", flush=True)
        r = run_ros2_case(*c)
        rows.append(r)
        print(f"  -> {r['status']} | fps={r['fps_measured']} df={r['idle_delta_frames']} cpu={r['cpu_pct']}% "
              f"rx={r['rx_count']} comm={r['gpu_committed']} enc={r['unique_encoded']} sub={r['unique_submitted']} "
              f"done={r['gpu_completed']} tf_rej={r['tf_rejected']} wk={r['wakeup_med_ms']}ms "
              f"cb2sub={r['cb_submit_med_ms']}/{r['cb_submit_p95_ms']}ms {r['notes']}", flush=True)
        with open(out_csv, "w", newline="") as f:
            w = csv.DictWriter(f, fieldnames=fields)
            w.writeheader()
            w.writerows(rows)

    fails = sum(1 for r in rows if r["status"] != "PASS")
    print(f"\n=== Summary: {len(rows) - fails}/{len(rows)} PASS ===", flush=True)
    return 0 if fails == 0 else 1


if __name__ == "__main__":
    sys.exit(main())

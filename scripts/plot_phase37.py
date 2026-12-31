#!/usr/bin/env python3
"""Generate 12 publication-quality English charts for Phase 3.7 results."""

import csv
import json
import math
import statistics as st
from collections import defaultdict
from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np

ROOT = Path(__file__).resolve().parent.parent
BENCH = ROOT / "results" / "phase_3_7" / "benchmarks"
SOAK = ROOT / "results" / "phase_3_7" / "stability"
P36_CSV = ROOT / "results" / "phase_3_6" / "event_driven_comparison.csv"
OUT = ROOT / "results" / "phase_3_7" / "plots"
OUT.mkdir(parents=True, exist_ok=True)

C_EV = "#2563EB"   # Blue
C_FX = "#0D9488"   # Teal
C_RV = "#DC2626"   # Red
C_OR = "#D97706"   # Amber
C_GY = "#64748B"   # Slate

plt.rcParams.update({
    "figure.dpi": 140,
    "savefig.dpi": 150,
    "axes.spines.top": False,
    "axes.spines.right": False,
    "axes.grid": True,
    "grid.alpha": 0.25,
    "font.size": 10,
    "axes.titlesize": 12,
    "axes.titleweight": "bold",
})

SHORT_NAMES = {
    "D0_Idle": "D0\nIdle",
    "D1_Static_1M": "D1\nStatic 1M",
    "D2_Dyn_100K_10Hz": "D2\n100K@10Hz",
    "D3_Dyn_500K_10Hz": "D3\n500K@10Hz",
    "D4_Dyn_1M_10Hz": "D4\n1M@10Hz",
    "D5_Dyn_1M_30Hz": "D5\n1M@30Hz",
    "D6_KITTI_07": "D6\nKITTI 07",
    "D7_CamMotion_1M_Static": "D7\nCam+1M",
    "D8_CamMotion_1M_10Hz": "D8\nCam+1M@10",
    "S1_Static_5M": "S1\nStatic 5M",
    "S2_Dyn_2M_30Hz": "S2\n2M@30Hz",
}
MAIN_SCENS = [
    "D0_Idle", "D1_Static_1M", "D2_Dyn_100K_10Hz", "D3_Dyn_500K_10Hz",
    "D4_Dyn_1M_10Hz", "D5_Dyn_1M_30Hz", "D6_KITTI_07",
]


def ci95(vals):
    n = len(vals)
    if n < 2:
        return 0.0
    t_tbl = {2: 12.706, 3: 4.303, 4: 3.182, 5: 2.776445}
    return t_tbl.get(n, 1.96) * st.stdev(vals) / math.sqrt(n)


def load_group(path: Path):
    rows = list(csv.DictReader(open(path)))
    g = defaultdict(list)
    for r in rows:
        if r.get("validity") in ("VALID", "VALID_WITH_DROPS"):
            g[(r["scenario"], r["target"])].append(r)
    return g


def col_mean_ci(g, sc, tg, key):
    vals = [float(r[key]) for r in g.get((sc, tg), []) if r.get(key) not in ("", "N/A", None)]
    if not vals:
        return 0.0, 0.0
    return st.mean(vals), ci95(vals)


def save(fig, name):
    fig.tight_layout()
    fig.savefig(OUT / name, bbox_inches="tight")
    plt.close(fig)
    print(f"Saved {name}")


def main():
    gm = load_group(BENCH / "final_benchmark.csv")
    gs = load_group(BENCH / "stress_benchmark.csv")

    # 1. Controlled 60 Hz CPU comparison
    fig, ax = plt.subplots(figsize=(10.5, 5.2))
    x = np.arange(len(MAIN_SCENS))
    w = 0.36
    fm, fc = zip(*[col_mean_ci(gm, s, "bamboviz_fixed", "cpu_pct") for s in MAIN_SCENS])
    rm, rc = zip(*[col_mean_ci(gm, s, "rviz2_60hz", "cpu_pct") for s in MAIN_SCENS])
    b1 = ax.bar(x - w/2, fm, w, yerr=fc, capsize=3, color=C_FX, label="bamboviz Fixed-rate 60 Hz")
    b2 = ax.bar(x + w/2, rm, w, yerr=rc, capsize=3, color=C_RV, label="RViz2 60 Hz")
    ax.set_xticks(x)
    ax.set_xticklabels([SHORT_NAMES[s] for s in MAIN_SCENS])
    ax.set_ylabel("Process CPU Utilization (% of 1 core)")
    ax.set_title("Exp. 1: Controlled 60 Hz CPU Comparison (Mean ± 95% CI, n=5 × 30 s)")
    ax.legend()
    for rect, v in zip(b1, fm):
        ax.text(rect.get_x() + rect.get_width()/2, v + 1.5, f"{v:.1f}", ha="center", fontsize=8)
    for rect, v in zip(b2, rm):
        ax.text(rect.get_x() + rect.get_width()/2, v + 1.5, f"{v:.1f}", ha="center", fontsize=8)
    save(fig, "01_controlled_cpu_60hz.png")

    # 2. Practical Event-driven CPU comparison
    fig, ax = plt.subplots(figsize=(10.5, 5.2))
    em, ec = zip(*[col_mean_ci(gm, s, "bamboviz_event", "cpu_pct") for s in MAIN_SCENS])
    b1 = ax.bar(x - w/2, em, w, yerr=ec, capsize=3, color=C_EV, label="bamboviz Event-driven (default)")
    b2 = ax.bar(x + w/2, rm, w, yerr=rc, capsize=3, color=C_RV, label="RViz2 60 Hz")
    ax.set_xticks(x)
    ax.set_xticklabels([SHORT_NAMES[s] for s in MAIN_SCENS])
    ax.set_ylabel("Process CPU Utilization (% of 1 core)")
    ax.set_title("Exp. 2: Practical Application CPU Comparison (Mean ± 95% CI, n=5 × 30 s)")
    ax.legend()
    for rect, v in zip(b1, em):
        ax.text(rect.get_x() + rect.get_width()/2, v + 1.5, f"{v:.1f}", ha="center", fontsize=8)
    for rect, v in zip(b2, rm):
        ax.text(rect.get_x() + rect.get_width()/2, v + 1.5, f"{v:.1f}", ha="center", fontsize=8)
    save(fig, "02_practical_cpu_event_driven.png")

    # 3. Memory RSS & PSS comparison
    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(13, 4.8), sharey=True)
    w3 = 0.26
    for ax, metric, title in [(ax1, "rss_mb", "RSS Memory (MiB)"), (ax2, "pss_mb", "PSS Memory (MiB)")]:
        for idx, (tg, lbl, clr) in enumerate([
            ("bamboviz_event", "bamboviz Event", C_EV),
            ("bamboviz_fixed", "bamboviz Fixed 60 Hz", C_FX),
            ("rviz2_60hz", "RViz2 60 Hz", C_RV),
        ]):
            m, c = zip(*[col_mean_ci(gm, s, tg, metric) for s in MAIN_SCENS])
            ax.bar(x + (idx - 1) * w3, m, w3, yerr=c, capsize=2, color=clr, label=lbl)
        ax.set_xticks(x)
        ax.set_xticklabels([SHORT_NAMES[s] for s in MAIN_SCENS], fontsize=8.5)
        ax.set_title(title)
        ax.set_ylabel("MiB" if ax is ax1 else "")
    ax1.legend(fontsize=8.5)
    fig.suptitle("Process Memory Footprint (Mean ± 95% CI, n=5)", fontweight="bold")
    save(fig, "03_memory_rss_pss_comparison.png")

    # 4. Message conservation (rx vs committed vs encoded vs submitted vs completed)
    dyn_scens = ["D2_Dyn_100K_10Hz", "D3_Dyn_500K_10Hz", "D4_Dyn_1M_10Hz", "D5_Dyn_1M_30Hz", "D6_KITTI_07"]
    fig, ax = plt.subplots(figsize=(10.8, 5.0))
    xd = np.arange(len(dyn_scens))
    w4 = 0.16
    for idx, (k, lbl, clr) in enumerate([
        ("rx_d", "Received (rx)", "#334155"),
        ("gpu_committed_d", "GPU Committed", C_EV),
        ("unique_encoded_d", "Unique Encoded", C_FX),
        ("unique_submitted_d", "Post-Submit", "#16A34A"),
        ("gpu_completed_d", "GPU Completed", C_OR),
    ]):
        vals = [col_mean_ci(gm, s, "bamboviz_event", k)[0] for s in dyn_scens]
        ax.bar(xd + (idx - 2) * w4, vals, w4, color=clr, label=lbl)
    ax.set_xticks(xd)
    ax.set_xticklabels([SHORT_NAMES[s] for s in dyn_scens])
    ax.set_ylabel("Messages per 30 s Window (mean, n=5)")
    ax.set_title("Pipeline Message Accounting (bamboviz Event-driven, Zero TF Rejects)")
    ax.legend(ncol=3, fontsize=8.5)
    save(fig, "04_throughput_conservation.png")

    # 5. Latency breakdown (Event vs Fixed, median & P95 cb->submit)
    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(13, 4.9))
    for ax, tg, title in [
        (ax1, "bamboviz_event", "Event-driven Latency (ms)"),
        (ax2, "bamboviz_fixed", "Fixed-rate 60 Hz Latency (ms)"),
    ]:
        stages = [
            ("wakeup_med_ms", "Wake-up", "#94A3B8"),
            ("cb_upload_med_ms", "cb → Upload", C_EV),
            ("cb_encode_med_ms", "cb → Encode", C_FX),
            ("cb_submit_med_ms", "cb → Submit (Med)", "#16A34A"),
            ("cb_submit_p95_ms", "cb → Submit (P95)", C_OR),
        ]
        ws = 0.16
        for idx, (k, lbl, clr) in enumerate(stages):
            vals = [col_mean_ci(gm, s, tg, k)[0] for s in dyn_scens]
            ax.bar(xd + (idx - 2) * ws, vals, ws, color=clr, label=lbl)
        ax.set_xticks(xd)
        ax.set_xticklabels([SHORT_NAMES[s] for s in dyn_scens], fontsize=8.5)
        ax.set_ylabel("Milliseconds (steady_clock)")
        ax.set_title(title)
        ax.set_ylim(0, 32)
    ax1.legend(fontsize=8)
    fig.suptitle("End-to-End Callback Latency Breakdown (n=5 means of per-run medians/P95)", fontweight="bold")
    save(fig, "05_latency_breakdown.png")

    # 6. External Xlib Visual Freshness + Max Stale Interval
    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(11.5, 4.6))
    frows = list(csv.DictReader(open(BENCH / "visual_freshness_xlib.csv")))
    tgts = [r["target"] for r in frows]
    obs_hz = [float(r["observed_update_hz"]) for r in frows]
    cap_hz = [float(r["capture_hz"]) for r in frows]
    xx = np.arange(len(tgts))
    ax1.bar(xx - 0.18, obs_hz, 0.35, color=C_EV, label="Observed Update Hz")
    ax1.bar(xx + 0.18, cap_hz, 0.35, color="#94A3B8", label="Xlib Capture Hz")
    ax1.axhline(10.0, color=C_RV, linestyle="--", linewidth=1.2, label="Input Rate (10 Hz)")
    ax1.set_xticks(xx)
    ax1.set_xticklabels(tgts)
    ax1.set_ylabel("Hz")
    ax1.set_title("External Xlib Visual Freshness (100K@10 Hz, 10 s)")
    ax1.legend(fontsize=8)

    st_ev = [max([float(r["longest_stale_ms"]) for r in gm[(s, "bamboviz_event")] if r["longest_stale_ms"] not in ("", "N/A")], default=0) for s in dyn_scens]
    st_fx = [max([float(r["longest_stale_ms"]) for r in gm[(s, "bamboviz_fixed")] if r["longest_stale_ms"] not in ("", "N/A")], default=0) for s in dyn_scens]
    ax2.bar(xd - 0.18, st_ev, 0.35, color=C_EV, label="Event-driven (worst run)")
    ax2.bar(xd + 0.18, st_fx, 0.35, color=C_FX, label="Fixed-rate 60 Hz (worst run)")
    ax2.set_xticks(xd)
    ax2.set_xticklabels([SHORT_NAMES[s] for s in dyn_scens], fontsize=8.5)
    ax2.set_ylabel("Max Inter-Submit Gap (ms)")
    ax2.set_title("Worst-Case Stale Interval (incl. FastDDS bursts)")
    ax2.legend(fontsize=8)
    save(fig, "06_freshness_xlib_and_stale.png")

    # 7. Camera Motion (D7-D8) & Stress (S1-S2)
    cs_list = [
        (gm, "D7_CamMotion_1M_Static"), (gm, "D8_CamMotion_1M_10Hz"),
        (gs, "S1_Static_5M"), (gs, "S2_Dyn_2M_30Hz"),
    ]
    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(12, 4.7))
    xc = np.arange(len(cs_list))
    ev_c, ev_ce = zip(*[col_mean_ci(g, s, "bamboviz_event", "cpu_pct") for g, s in cs_list])
    fx_c, fx_ce = zip(*[col_mean_ci(g, s, "bamboviz_fixed", "cpu_pct") for g, s in cs_list])
    ax1.bar(xc - 0.18, ev_c, 0.35, yerr=ev_ce, capsize=3, color=C_EV, label="Event-driven")
    ax1.bar(xc + 0.18, fx_c, 0.35, yerr=fx_ce, capsize=3, color=C_FX, label="Fixed-rate 60 Hz")
    ax1.set_xticks(xc)
    ax1.set_xticklabels([SHORT_NAMES[s] for _, s in cs_list])
    ax1.set_ylabel("CPU Utilization (%)")
    ax1.set_title("Camera Motion & Stress CPU (Mean ± 95% CI)")
    ax1.legend()

    ev_r, ev_re = zip(*[col_mean_ci(g, s, "bamboviz_event", "rss_mb") for g, s in cs_list])
    fx_r, fx_re = zip(*[col_mean_ci(g, s, "bamboviz_fixed", "rss_mb") for g, s in cs_list])
    ax2.bar(xc - 0.18, ev_r, 0.35, yerr=ev_re, capsize=3, color=C_EV, label="Event-driven")
    ax2.bar(xc + 0.18, fx_r, 0.35, yerr=fx_re, capsize=3, color=C_FX, label="Fixed-rate 60 Hz")
    ax2.set_xticks(xc)
    ax2.set_xticklabels([SHORT_NAMES[s] for _, s in cs_list])
    ax2.set_ylabel("RSS (MiB)")
    ax2.set_title("Camera Motion & Stress RSS (S1 Event n=4*)")
    save(fig, "07_camera_motion_and_stress.png")

    # 8. Startup time breakdown
    st_scens = ["D0_Idle", "D1_Static_1M", "D4_Dyn_1M_10Hz", "D5_Dyn_1M_30Hz", "D6_KITTI_07"]
    xs = np.arange(len(st_scens))
    fig, ax = plt.subplots(figsize=(10, 4.8))
    for idx, (tg, lbl, clr) in enumerate([
        ("bamboviz_event", "bamboviz Event (window visible)", C_EV),
        ("bamboviz_fixed", "bamboviz Fixed (window visible)", C_FX),
        ("rviz2_60hz", "RViz2 60 Hz (window visible)", C_RV),
    ]):
        m, c = zip(*[col_mean_ci(gm, s, tg, "startup_win_ms") for s in st_scens])
        ax.bar(xs + (idx - 1) * 0.26, m, 0.26, yerr=c, capsize=3, color=clr, label=lbl)
    ax.set_xticks(xs)
    ax.set_xticklabels([SHORT_NAMES[s] for s in st_scens])
    ax.set_ylabel("Startup Time to Window Visible (ms)")
    ax.set_title("Startup Time Comparison (Mean ± 95% CI, n=5)")
    ax.legend()
    save(fig, "08_startup_breakdown.png")

    # 9-11. 4 x 1800s Soak plots
    soak_items = [
        ("idle", "Idle (0 pts)", C_GY),
        ("static_1m", "Static 1M", C_FX),
        ("dynamic_1m_10hz", "Dynamic 1M @ 10 Hz", C_EV),
        ("kitti_seq07", "KITTI Seq 07 Loop", C_OR),
    ]
    soak_data = {}
    for key, _, _ in soak_items:
        p = SOAK / f"soak_{key}.csv"
        if p.exists():
            soak_data[key] = list(csv.DictReader(open(p)))

    if soak_data:
        fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(13, 4.8))
        for key, lbl, clr in soak_items:
            rows = soak_data.get(key, [])
            if not rows: continue
            t_min = [float(r["elapsed_s"]) / 60.0 for r in rows]
            rss = [float(r["rss_mb"]) for r in rows]
            pss = [float(r["pss_mb"]) for r in rows]
            ax1.plot(t_min, rss, color=clr, linewidth=1.6, label=lbl)
            ax2.plot(t_min, pss, color=clr, linewidth=1.6, label=lbl)
        ax1.set_title("RSS over 30 Minutes (1,800 s)")
        ax2.set_title("PSS over 30 Minutes (1,800 s)")
        for ax in (ax1, ax2):
            ax.set_xlabel("Elapsed Time (minutes)")
            ax.set_ylabel("Memory (MiB)")
            ax.set_xlim(0, 30.5)
        ax1.legend(fontsize=8.5, loc="center right")
        fig.suptitle("Phase 3.7 Long-Term Stability: Memory Footprint (4 × 1,800 s)", fontweight="bold")
        save(fig, "09_soak_memory_1800s.png")

        fig, ax = plt.subplots(figsize=(10.5, 4.8))
        for key, lbl, clr in soak_items:
            rows = soak_data.get(key, [])
            if not rows: continue
            t_min = [float(r["elapsed_s"]) / 60.0 for r in rows]
            cpu = [float(r["cpu_pct"]) for r in rows]
            ax.plot(t_min, cpu, color=clr, linewidth=1.3, alpha=0.88, label=lbl)
        ax.set_xlabel("Elapsed Time (minutes)")
        ax.set_ylabel("CPU Utilization (%)")
        ax.set_xlim(0, 30.5)
        ax.set_title("Phase 3.7 Long-Term Stability: CPU Utilization (4 × 1,800 s)")
        ax.legend(fontsize=9)
        save(fig, "10_soak_cpu_1800s.png")

        fig, (ax1, ax2, ax3) = plt.subplots(1, 3, figsize=(14, 4.3))
        for key, lbl, clr in soak_items:
            rows = soak_data.get(key, [])
            if not rows: continue
            t_min = [float(r["elapsed_s"]) / 60.0 for r in rows]
            ax1.plot(t_min, [int(r["threads"]) for r in rows], color=clr, label=lbl)
            ax2.plot(t_min, [int(r["fds"]) for r in rows], color=clr, label=lbl)
            ax3.plot(t_min, [int(r["active_gpu_buffers"]) for r in rows], color=clr, label=lbl)
        ax1.set_title("Thread Count")
        ax2.set_title("Open File Descriptors")
        ax3.set_title("Active GPU Buffers")
        for ax in (ax1, ax2, ax3):
            ax.set_xlabel("Minutes")
            ax.set_xlim(0, 30.5)
        ax1.legend(fontsize=8)
        fig.suptitle("Phase 3.7 Long-Term Stability: Threads, FDs & GPU Buffers (4 × 1,800 s)", fontweight="bold")
        save(fig, "11_soak_threads_fds_buffers.png")

    # 12. Phase 3.6 pacing bug vs Phase 3.7 fixed-grid pacing
    if P36_CSV.exists():
        p36 = list(csv.DictReader(open(P36_CSV)))
        pairs = [
            ("Static_1M_Once", "D1_Static_1M", "Static 1M"),
            ("Dyn_100K_10Hz", "D2_Dyn_100K_10Hz", "100K@10Hz"),
            ("Dyn_1M_10Hz", "D4_Dyn_1M_10Hz", "1M@10Hz"),
            ("Dyn_1M_30Hz", "D5_Dyn_1M_30Hz", "1M@30Hz"),
            ("KITTI_64ch_07", "D6_KITTI_07", "KITTI 07"),
        ]
        f36, f37 = [], []
        for s36, s37, _ in pairs:
            v36 = [float(r["actual_fps"]) for r in p36 if r["mode"] == "fixed_rate" and r["scenario"] == s36 and int(r["rx_count"]) > 0]
            f36.append(st.mean(v36) if v36 else 0.0)
            f37.append(col_mean_ci(gm, s37, "bamboviz_fixed", "fps")[0])
        fig, ax = plt.subplots(figsize=(9.5, 4.7))
        xp = np.arange(len(pairs))
        b1 = ax.bar(xp - 0.18, f36, 0.35, color=C_OR, label="Phase 3.6 Fixed-rate (pre-fix drift)")
        b2 = ax.bar(xp + 0.18, f37, 0.35, color=C_FX, label="Phase 3.7 Fixed-rate (fixed-grid lock)")
        ax.axhline(60.0, color=C_RV, linestyle="--", linewidth=1.2, label="Target 60.0 Hz")
        ax.set_xticks(xp)
        ax.set_xticklabels([p[2] for p in pairs])
        ax.set_ylabel("Measured Render Rate (Hz)")
        ax.set_ylim(50, 78)
        ax.set_title("Phase 3.6 vs Phase 3.7 Fixed-Rate 60 Hz Pacing Audit")
        ax.legend(fontsize=8.5)
        for rect, v in zip(b1, f36):
            ax.text(rect.get_x() + rect.get_width()/2, v + 0.5, f"{v:.1f}", ha="center", fontsize=8.5)
        for rect, v in zip(b2, f37):
            ax.text(rect.get_x() + rect.get_width()/2, v - 1.4, f"{v:.1f}", ha="center", color="white", fontweight="bold", fontsize=8.5)
        save(fig, "12_phase36_audit_vs_phase37.png")


if __name__ == "__main__":
    main()

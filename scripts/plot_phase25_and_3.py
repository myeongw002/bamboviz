#!/usr/bin/env python3
"""Generate Phase 2.5, Phase 3, and RViz2 comparison plots from CSV logs.

Uses only stdlib csv + numpy + matplotlib (no pandas dependency).
Never modifies existing Phase 2 files under results/.
"""

import csv
import math
import os
from collections import defaultdict
from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np


ROOT = Path("/home/myungw00/PROJECT/bamboviz")


def read_csv_rows(path: Path):
    if not path.exists():
        print(f"[warn] Missing CSV: {path}")
        return []
    with path.open("r", newline="", encoding="utf-8") as f:
        return list(csv.DictReader(f))


def to_float(val, default=math.nan):
    if val is None:
        return default
    s = str(val).strip()
    if s in ("", "N/A", "nan", "NaN"):
        return default
    try:
        return float(s)
    except ValueError:
        return default


def style_axes(ax):
    ax.grid(True, axis="y", linestyle="--", alpha=0.35)
    ax.set_axisbelow(True)
    ax.spines["top"].set_visible(False)
    ax.spines["right"].set_visible(False)


def plot_phase25(csv_path: Path, out_dir: Path):
    rows = read_csv_rows(csv_path)
    if not rows:
        return
    out_dir.mkdir(parents=True, exist_ok=True)

    # 1) Buffer audit: upload_ms_per_frame vs upload_ms_per_actual_upload
    groups = defaultdict(list)
    for r in rows:
        if r.get("suite") == "buffer_audit_1M_20Hz_mutated":
            groups[r["buffer_strategy"]].append(r)

    order = [
        "PersistentWriteBuffer",
        "SyncStagingDoubleBuffer",
        "SyncStagingTripleBuffer",
        "AsyncStagingDoubleBuffer",
        "AsyncStagingTripleBuffer",
    ]
    labels = [k for k in order if k in groups]
    if labels:
        short = [
            k.replace("PersistentWriteBuffer", "Persistent\nWriteBuf")
             .replace("SyncStagingDoubleBuffer", "SyncStaging\nDouble")
             .replace("SyncStagingTripleBuffer", "SyncStaging\nTriple")
             .replace("AsyncStagingDoubleBuffer", "AsyncStaging\nDouble")
             .replace("AsyncStagingTripleBuffer", "AsyncStaging\nTriple")
            for k in labels
        ]
        per_frame = [np.mean([to_float(x["upload_ms_per_frame"]) for x in groups[k]]) for k in labels]
        per_actual = [np.mean([to_float(x["upload_ms_per_actual_upload"]) for x in groups[k]]) for k in labels]
        p95_actual = [np.mean([to_float(x["upload_p95_ms"]) for x in groups[k]]) for k in labels]
        cpu_pct = [np.mean([to_float(x["cpu_percent"]) for x in groups[k]]) for k in labels]
        avg_fps = [np.mean([to_float(x["avg_fps"]) for x in groups[k]]) for k in labels]

        fig, axes = plt.subplots(1, 2, figsize=(13, 5.2), dpi=140)
        x = np.arange(len(labels))
        w = 0.27
        ax = axes[0]
        b1 = ax.bar(x - w, per_frame, w, label="Per Render Frame (old metric)", color="#7b8794")
        b2 = ax.bar(x, per_actual, w, label="Per Actual Upload (mean)", color="#2b6cb0")
        b3 = ax.bar(x + w, p95_actual, w, label="Per Actual Upload (P95)", color="#dd6b20")
        ax.set_xticks(x)
        ax.set_xticklabels(short, fontsize=9)
        ax.set_ylabel("CPU Upload Time (ms)")
        ax.set_title("Phase 2.5 Audit: Upload Cost (1M @ 20 Hz, Mutated)")
        ax.legend(fontsize=8)
        style_axes(ax)
        for bars in (b1, b2, b3):
            for bar in bars:
                h = bar.get_height()
                ax.text(bar.get_x() + bar.get_width() / 2, h + 0.08, f"{h:.2f}",
                        ha="center", va="bottom", fontsize=7.5)

        ax2 = axes[1]
        bars_fps = ax2.bar(x - 0.18, avg_fps, 0.36, label="Avg FPS", color="#2f855a")
        ax2.set_xticks(x)
        ax2.set_xticklabels(short, fontsize=9)
        ax2.set_ylabel("Average FPS", color="#2f855a")
        ax2.set_ylim(0, max(avg_fps) * 1.2)
        ax2.set_title("Throughput vs CPU Usage (1M @ 20 Hz, Mutated)")
        style_axes(ax2)
        for bar in bars_fps:
            h = bar.get_height()
            ax2.text(bar.get_x() + bar.get_width() / 2, h + 50, f"{h:.0f}",
                     ha="center", va="bottom", fontsize=7.5, color="#22543d")

        ax2r = ax2.twinx()
        bars_cpu = ax2r.bar(x + 0.18, cpu_pct, 0.36, label="CPU % (1 core=100%)", color="#c53030", alpha=0.85)
        ax2r.set_ylabel("CPU % (1 core = 100%)", color="#c53030")
        ax2r.set_ylim(0, max(cpu_pct) * 1.35)
        ax2r.spines["top"].set_visible(False)
        for bar in bars_cpu:
            h = bar.get_height()
            ax2r.text(bar.get_x() + bar.get_width() / 2, h + 0.3, f"{h:.1f}%",
                      ha="center", va="bottom", fontsize=7.5, color="#9b2c2c")

        h1, l1 = ax2.get_legend_handles_labels()
        h2, l2 = ax2r.get_legend_handles_labels()
        ax2.legend(h1 + h2, l1 + l2, loc="upper right", fontsize=8)

        fig.tight_layout()
        p = out_dir / "buffer_audit_upload_comparison.png"
        fig.savefig(p)
        plt.close(fig)
        print(f"[plot] Saved {p}")

    # 2) Dynamic modes comparison (Repeated / Mutated / ProducerThread @ 10Hz & 30Hz)
    dgroups = defaultdict(list)
    for r in rows:
        if r.get("suite") == "dynamic_modes_1M":
            key = (float(r["update_hz"]), r["data_mode"])
            dgroups[key].append(r)

    modes = ["Repeated", "Mutated", "ProducerThread"]
    hzs = [10.0, 30.0]
    if dgroups:
        fig, axes = plt.subplots(1, 2, figsize=(12, 4.8), dpi=140)
        x = np.arange(len(modes))
        w = 0.35

        ax = axes[0]
        for i, hz in enumerate(hzs):
            vals = [np.mean([to_float(r["effective_upload_hz"]) for r in dgroups[(hz, m)]]) for m in modes]
            offset = (i - 0.5) * w
            bars = ax.bar(x + offset, vals, w, label=f"Target {int(hz)} Hz")
            for bar in bars:
                h = bar.get_height()
                ax.text(bar.get_x() + bar.get_width() / 2, h + 0.5, f"{h:.1f}",
                        ha="center", va="bottom", fontsize=8)
        ax.set_xticks(x)
        ax.set_xticklabels(modes)
        ax.set_ylabel("Effective Upload Rate (Hz)")
        ax.set_title("Dynamic Data Modes: Effective Upload Hz (1M)")
        ax.legend(fontsize=8.5)
        style_axes(ax)

        ax2 = axes[1]
        for i, hz in enumerate(hzs):
            vals = [np.mean([to_float(r["upload_ms_per_actual_upload"]) for r in dgroups[(hz, m)]]) for m in modes]
            offset = (i - 0.5) * w
            bars = ax2.bar(x + offset, vals, w, label=f"Target {int(hz)} Hz")
            for bar in bars:
                h = bar.get_height()
                ax2.text(bar.get_x() + bar.get_width() / 2, h + 0.02, f"{h:.2f}",
                         ha="center", va="bottom", fontsize=8)
        ax2.set_xticks(x)
        ax2.set_xticklabels(modes)
        ax2.set_ylabel("CPU Upload Time / Actual Upload (ms)")
        ax2.set_title("Dynamic Data Modes: Upload Latency (1M)")
        ax2.legend(fontsize=8.5)
        style_axes(ax2)

        fig.tight_layout()
        p = out_dir / "dynamic_modes_comparison.png"
        fig.savefig(p)
        plt.close(fig)
        print(f"[plot] Saved {p}")


def plot_phase3(csv_path: Path, out_dir: Path):
    rows = read_csv_rows(csv_path)
    if not rows:
        return
    out_dir.mkdir(parents=True, exist_ok=True)

    scens = [r["scenario"] for r in rows]
    x = np.arange(len(scens))

    # 1) Throughput (rx / proc / upload / unique Hz + replacement %)
    rx = [to_float(r["rx_hz"], 0.0) for r in rows]
    proc = [to_float(r["proc_hz"], 0.0) for r in rows]
    up = [to_float(r["upload_hz"], 0.0) for r in rows]
    uniq = [to_float(r["unique_hz"], 0.0) for r in rows]
    repl = [to_float(r["replace_pct"], 0.0) for r in rows]

    fig, axes = plt.subplots(1, 2, figsize=(13.5, 5.2), dpi=140)
    w = 0.2
    ax = axes[0]
    ax.bar(x - 1.5 * w, rx, w, label="Received Hz", color="#2b6cb0")
    ax.bar(x - 0.5 * w, proc, w, label="Processed Hz", color="#38a169")
    ax.bar(x + 0.5 * w, up, w, label="Uploaded Hz", color="#dd6b20")
    ax.bar(x + 1.5 * w, uniq, w, label="Unique Rendered Hz", color="#805ad5")
    ax.set_xticks(x)
    ax.set_xticklabels(scens, rotation=22, ha="right", fontsize=8.5)
    ax.set_ylabel("Frequency (Hz)")
    ax.set_title("Phase 3 ROS2 PointCloud2 Pipeline Throughput")
    ax.legend(fontsize=8)
    style_axes(ax)

    ax2 = axes[1]
    bars = ax2.bar(x, repl, 0.55, color="#c53030", alpha=0.88)
    ax2.set_xticks(x)
    ax2.set_xticklabels(scens, rotation=22, ha="right", fontsize=8.5)
    ax2.set_ylabel("Replaced Message Rate (%)")
    ax2.set_ylim(0, max(10.0, max(repl) * 1.25))
    ax2.set_title("Latest-Frame Backpressure (Replacement %)")
    style_axes(ax2)
    for bar in bars:
        h = bar.get_height()
        ax2.text(bar.get_x() + bar.get_width() / 2, h + 0.8, f"{h:.1f}%",
                 ha="center", va="bottom", fontsize=8)

    fig.tight_layout()
    p = out_dir / "ros2_throughput.png"
    fig.savefig(p)
    plt.close(fig)
    print(f"[plot] Saved {p}")

    # 2) Latency breakdown (median & P95)
    parse_m = [to_float(r["parse_med_ms"], 0.0) for r in rows]
    lat_proc = [to_float(r["lat_proc_med_ms"], 0.0) for r in rows]
    lat_sub = [to_float(r["lat_sub_med_ms"], 0.0) for r in rows]
    lat_sub_p95 = [to_float(r["lat_sub_p95_ms"], 0.0) for r in rows]
    lat_gpu = [to_float(r["lat_gpu_med_ms"], 0.0) for r in rows]

    fig, ax = plt.subplots(figsize=(11.5, 5.2), dpi=140)
    w = 0.16
    ax.bar(x - 2 * w, parse_m, w, label="Parse (med)", color="#718096")
    ax.bar(x - 1 * w, lat_proc, w, label="CB -> Proc End (med)", color="#3182ce")
    ax.bar(x + 0 * w, lat_sub, w, label="CB -> Submit (med)", color="#38a169")
    ax.bar(x + 1 * w, lat_sub_p95, w, label="CB -> Submit (P95)", color="#dd6b20")
    ax.bar(x + 2 * w, lat_gpu, w, label="CB -> GPU Done (med)", color="#805ad5")
    ax.set_xticks(x)
    ax.set_xticklabels(scens, rotation=20, ha="right", fontsize=8.5)
    ax.set_ylabel("Latency (ms, steady_clock)")
    ax.set_title("Phase 3 ROS2 End-to-End Pipeline Latency (Callback Domain)")
    ax.legend(fontsize=8.5)
    style_axes(ax)

    fig.tight_layout()
    p2 = out_dir / "ros2_latency.png"
    fig.savefig(p2)
    plt.close(fig)
    print(f"[plot] Saved {p2}")


def plot_rviz2_cmp(csv_path: Path, out_dir: Path):
    rows = read_csv_rows(csv_path)
    if not rows:
        return
    out_dir.mkdir(parents=True, exist_ok=True)

    scens = []
    for r in rows:
        if r["scenario"] not in scens:
            scens.append(r["scenario"])

    def agg(app, scen, col):
        vals = [to_float(r[col]) for r in rows if r["app"] == app and r["scenario"] == scen]
        vals = [v for v in vals if not math.isnan(v) and v >= 0]
        if not vals:
            return 0.0, 0.0
        return float(np.mean(vals)), float(np.std(vals))

    metrics = [
        ("startup_window_ms", "Window Startup Time (ms)"),
        ("cpu_pct", "CPU % (1 core = 100%)"),
        ("ram_rss_mb", "RAM RSS (MiB)"),
        ("ram_pss_mb", "RAM PSS (MiB)"),
        ("sys_gpu_util_pct", "System GPU Util (%)"),
        ("sys_vram_used_mb", "System VRAM Used (MiB)*"),
    ]

    fig, axes = plt.subplots(2, 3, figsize=(14.5, 8.2), dpi=140)
    x = np.arange(len(scens))
    w = 0.36
    for ax, (col, title) in zip(axes.flat, metrics):
        b_mean, b_std = zip(*(agg("bamboviz", s, col) for s in scens))
        r_mean, r_std = zip(*(agg("rviz2", s, col) for s in scens))
        b1 = ax.bar(x - w / 2, b_mean, w, yerr=b_std, capsize=3, label="bamboviz", color="#2b6cb0")
        b2 = ax.bar(x + w / 2, r_mean, w, yerr=r_std, capsize=3, label="rviz2", color="#dd6b20")
        ax.set_xticks(x)
        ax.set_xticklabels(scens, rotation=16, ha="right", fontsize=8.5)
        ax.set_title(title, fontsize=10.5)
        ax.legend(fontsize=8)
        style_axes(ax)
        ymax = max(max(b_mean), max(r_mean), 1.0)
        ax.set_ylim(0, ymax * 1.25)
        for bars in (b1, b2):
            for bar in bars:
                h = bar.get_height()
                if h > 0:
                    ax.text(bar.get_x() + bar.get_width() / 2, h + ymax * 0.02,
                            f"{h:.1f}" if h < 100 else f"{h:.0f}",
                            ha="center", va="bottom", fontsize=7.2)

    fig.suptitle("Black-Box Comparison: bamboviz vs RViz2 (ROS2 Jazzy, RTX 5070)\n*System-wide VRAM via nvidia-smi (not per-process)",
                 fontsize=12, y=0.99)
    fig.tight_layout(rect=[0, 0, 1, 0.94])
    p = out_dir / "rviz2_vs_bamboviz.png"
    fig.savefig(p)
    plt.close(fig)
    print(f"[plot] Saved {p}")


def main():
    plot_phase25(ROOT / "results/phase_2_5/audit_benchmark.csv", ROOT / "results/phase_2_5")
    plot_phase3(ROOT / "results/phase_3/ros2_bench.csv", ROOT / "results/phase_3")
    plot_rviz2_cmp(ROOT / "results/rviz2_comparison/rviz2_vs_bamboviz.csv", ROOT / "results/rviz2_comparison")


if __name__ == "__main__":
    main()

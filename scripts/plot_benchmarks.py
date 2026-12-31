#!/usr/bin/env python3
"""Generate Phase 2 benchmark plots from raw CSV outputs (no pandas required)."""

import argparse
import csv
import os
from collections import defaultdict
import numpy as np
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt


def load_csv(path):
    if not os.path.exists(path):
        return []
    with open(path, newline="") as f:
        return list(csv.DictReader(f))


def group_mean_std(rows, key_fn, val_col):
    buckets = defaultdict(list)
    for r in rows:
        try:
            v = float(r[val_col])
            if np.isfinite(v):
                buckets[key_fn(r)].append(v)
        except (KeyError, ValueError):
            pass
    keys = sorted(buckets.keys())
    means = [float(np.mean(buckets[k])) for k in keys]
    stds = [float(np.std(buckets[k])) for k in keys]
    return keys, means, stds


def style_ax(ax, title, xlabel, ylabel, log_x=False):
    ax.set_title(title, fontsize=12, fontweight="bold", pad=10)
    ax.set_xlabel(xlabel, fontsize=10)
    ax.set_ylabel(ylabel, fontsize=10)
    if log_x:
        ax.set_xscale("log")
    ax.grid(True, linestyle="--", alpha=0.35)
    ax.spines["top"].set_visible(False)
    ax.spines["right"].set_visible(False)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--input-dir", default="results")
    ap.add_argument("--output-dir", default="results/plots")
    args = ap.parse_args()
    os.makedirs(args.output_dir, exist_ok=True)

    raw = load_csv(os.path.join(args.input_dir, "benchmark_raw.csv"))
    scaling = [r for r in raw if r["suite"] == "scaling_1280x720"]
    bstrat = [r for r in raw if r["suite"] == "buffer_strategy_1M_20Hz"]
    ufreq = [r for r in raw if r["suite"] == "update_freq_1M"]
    rmode = [r for r in raw if r["suite"] == "render_mode_1M"]
    dists = [r for r in raw if r["suite"] == "distribution_1M_quad3px"]

    bamboui_30s = load_csv(os.path.join(args.input_dir, "bamboui_1M_30s.csv"))
    standalone_30s = load_csv(os.path.join(args.input_dir, "standalone_1M_30s.csv"))
    bamboui_scaling = load_csv(os.path.join(args.input_dir, "bamboui_scaling.csv"))

    # 1. Point Count vs FPS
    if scaling:
        xs, ys, es = group_mean_std(scaling, lambda r: int(r["point_count"]), "avg_fps")
        fig, ax = plt.subplots(figsize=(8, 4.8))
        ax.errorbar(xs, ys, yerr=es, marker="o", capsize=4, linewidth=2, color="#1f77b4", label="Dawn Standalone (1280x720, PointList)")
        if bamboui_scaling:
            bx, by, be = group_mean_std(bamboui_scaling, lambda r: int(r["point_count"]), "avg_fps")
            ax.errorbar(bx, by, yerr=be, marker="s", capsize=4, linewidth=2, color="#ff7f0e", label="BamboUI Integrated (1280x720, PointList)")
        style_ax(ax, "Point Count vs Average FPS (RTX 5070 / Vulkan)", "Point Count", "Average FPS", log_x=True)
        ax.legend()
        fig.tight_layout()
        fig.savefig(os.path.join(args.output_dir, "point_count_vs_fps.png"), dpi=150)
        plt.close(fig)

    # 2. Point Count vs Frame Time (Median, P95, P99, GPU)
    if scaling:
        fig, ax = plt.subplots(figsize=(8, 4.8))
        for col, lbl, mk, clr in [
            ("median_frame_ms", "Median Frame Time", "o", "#1f77b4"),
            ("p95_frame_ms", "P95 Frame Time", "^", "#ff7f0e"),
            ("p99_frame_ms", "P99 Frame Time", "s", "#d62728"),
            ("avg_gpu_ms", "GPU Render Time (TimestampQuery)", "D", "#2ca02c"),
        ]:
            xs, ys, _ = group_mean_std(scaling, lambda r: int(r["point_count"]), col)
            if xs and any(v >= 0 for v in ys):
                ax.plot(xs, ys, marker=mk, linewidth=2, color=clr, label=lbl)
        style_ax(ax, "Point Count vs Frame Time & GPU Time (1280x720)", "Point Count", "Time (ms)", log_x=True)
        ax.legend()
        fig.tight_layout()
        fig.savefig(os.path.join(args.output_dir, "point_count_vs_frame_time.png"), dpi=150)
        plt.close(fig)

    # 3. Point Count vs CPU Usage
    if scaling:
        xs, ys, es = group_mean_std(scaling, lambda r: int(r["point_count"]), "cpu_percent")
        fig, ax = plt.subplots(figsize=(8, 4.8))
        ax.errorbar(xs, ys, yerr=es, marker="o", capsize=4, linewidth=2, color="#9467bd")
        style_ax(ax, "Point Count vs Process CPU Usage", "Point Count", "CPU Usage (% of 1 core)", log_x=True)
        fig.tight_layout()
        fig.savefig(os.path.join(args.output_dir, "point_count_vs_cpu.png"), dpi=150)
        plt.close(fig)

    # 4. Point Count vs RAM (RSS & PSS)
    if scaling:
        fig, ax = plt.subplots(figsize=(8, 4.8))
        for col, lbl, clr in [("ram_rss_mb", "RSS (MiB)", "#1f77b4"), ("ram_pss_mb", "PSS (MiB)", "#17becf")]:
            xs, ys, _ = group_mean_std(scaling, lambda r: int(r["point_count"]), col)
            ax.plot(xs, ys, marker="o", linewidth=2, color=clr, label=lbl)
        style_ax(ax, "Point Count vs Process RAM Usage", "Point Count", "Memory (MiB)", log_x=True)
        ax.legend()
        fig.tight_layout()
        fig.savefig(os.path.join(args.output_dir, "point_count_vs_ram.png"), dpi=150)
        plt.close(fig)

    # 5. Point Count vs VRAM Usage
    if scaling:
        xs, ys, es = group_mean_std(scaling, lambda r: int(r["point_count"]), "vram_used_mb")
        fig, ax = plt.subplots(figsize=(8, 4.8))
        ax.errorbar(xs, ys, yerr=es, marker="o", capsize=4, linewidth=2, color="#8c564b")
        style_ax(ax, "Point Count vs System VRAM Used (nvidia-smi)", "Point Count", "VRAM Used (MiB)", log_x=True)
        fig.tight_layout()
        fig.savefig(os.path.join(args.output_dir, "point_count_vs_vram.png"), dpi=150)
        plt.close(fig)

    # 6. Update Frequency vs Upload Time & FPS
    if ufreq:
        xs, ys, es = group_mean_std(ufreq, lambda r: float(r["update_hz"]), "avg_upload_ms")
        _, f_ys, _ = group_mean_std(ufreq, lambda r: float(r["update_hz"]), "avg_fps")
        fig, ax1 = plt.subplots(figsize=(8, 4.8))
        ax1.bar(xs, ys, width=3.5, color="#1f77b4", alpha=0.8, label="Avg Upload CPU Time (ms/frame)")
        style_ax(ax1, "Update Frequency vs Upload Time & FPS (1M Points)", "Update Frequency (Hz)", "Avg Upload Time (ms/frame)")
        ax2 = ax1.twinx()
        ax2.plot(xs, f_ys, color="#d62728", marker="o", linewidth=2, label="Average FPS")
        ax2.set_ylabel("Average FPS", fontsize=10, color="#d62728")
        fig.legend(loc="upper right", bbox_to_anchor=(0.88, 0.88))
        fig.tight_layout()
        fig.savefig(os.path.join(args.output_dir, "update_freq_vs_upload_time.png"), dpi=150)
        plt.close(fig)

    # 7. Standalone vs BamboUI Integration (1M Points, 5s+30s x 3)
    if standalone_30s or bamboui_30s:
        labels, fps_m, fps_s, med_m = [], [], [], []
        if standalone_30s:
            labels.append("Dawn Standalone\n(1M, 30s×3)")
            vals = [float(r["avg_fps"]) for r in standalone_30s]
            mvals = [float(r["median_frame_ms"]) for r in standalone_30s]
            fps_m.append(np.mean(vals)); fps_s.append(np.std(vals)); med_m.append(np.mean(mvals))
        if bamboui_30s:
            labels.append("BamboUI Integrated\n(1M, 30s×3)")
            vals = [float(r["avg_fps"]) for r in bamboui_30s]
            mvals = [float(r["median_frame_ms"]) for r in bamboui_30s]
            fps_m.append(np.mean(vals)); fps_s.append(np.std(vals)); med_m.append(np.mean(mvals))
        fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(9.5, 4.6))
        colors = ["#1f77b4", "#ff7f0e"][:len(labels)]
        ax1.bar(labels, fps_m, yerr=fps_s, capsize=5, color=colors, width=0.5)
        style_ax(ax1, "1M Points: Average FPS", "", "FPS")
        ax2.bar(labels, med_m, color=colors, width=0.5)
        style_ax(ax2, "1M Points: Median Frame Time", "", "ms")
        fig.suptitle("Dawn Standalone vs BamboUI Integration Overhead (1M Points, 1280×720)", fontsize=12, fontweight="bold")
        fig.tight_layout()
        fig.savefig(os.path.join(args.output_dir, "standalone_vs_bamboui.png"), dpi=150)
        plt.close(fig)

    # 8. Buffer Update Strategy Comparison (1M @ 20Hz)
    if bstrat:
        keys, f_ys, f_es = group_mean_std(bstrat, lambda r: r["buffer_strategy"], "avg_fps")
        _, u_ys, _ = group_mean_std(bstrat, lambda r: r["buffer_strategy"], "avg_upload_ms")
        fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(10.5, 4.6))
        ax1.bar(range(len(keys)), f_ys, yerr=f_es, capsize=4, color="#2ca02c")
        ax1.set_xticks(range(len(keys))); ax1.set_xticklabels(keys, rotation=18, ha="right", fontsize=8.5)
        style_ax(ax1, "Average FPS (1M @ 20Hz)", "", "FPS")
        ax2.bar(range(len(keys)), u_ys, color="#1f77b4")
        ax2.set_xticks(range(len(keys))); ax2.set_xticklabels(keys, rotation=18, ha="right", fontsize=8.5)
        style_ax(ax2, "Avg Upload CPU Time (ms)", "", "ms")
        fig.suptitle("Buffer Update Strategy Comparison (1M Points, 20Hz)", fontsize=12, fontweight="bold")
        fig.tight_layout()
        fig.savefig(os.path.join(args.output_dir, "buffer_strategy_comparison.png"), dpi=150)
        plt.close(fig)

    # 9. Render Mode Comparison (PointList vs InstancedQuad)
    if rmode:
        keys, ys, es = group_mean_std(rmode, lambda r: f"{r['point_mode']} {float(r['point_size_px']):.0f}px", "avg_gpu_ms")
        fig, ax = plt.subplots(figsize=(8, 4.5))
        ax.bar(range(len(keys)), ys, yerr=es, capsize=4, color="#9467bd")
        ax.set_xticks(range(len(keys))); ax.set_xticklabels(keys, fontsize=9.5)
        style_ax(ax, "1M Points: PointList vs Instanced Quad GPU Time", "", "GPU Time (ms)")
        fig.tight_layout()
        fig.savefig(os.path.join(args.output_dir, "render_mode_comparison.png"), dpi=150)
        plt.close(fig)

    # 10. Spatial Distribution / Overdraw (1M Quad 3px)
    if dists:
        keys, ys, es = group_mean_std(dists, lambda r: r["distribution"], "avg_gpu_ms")
        fig, ax = plt.subplots(figsize=(8.5, 4.5))
        ax.bar(range(len(keys)), ys, yerr=es, capsize=4, color="#d62728")
        ax.set_xticks(range(len(keys))); ax.set_xticklabels(keys, rotation=15, ha="right", fontsize=9)
        style_ax(ax, "1M Points (3px Quad): Distribution & Overdraw Impact", "", "GPU Time (ms)")
        fig.tight_layout()
        fig.savefig(os.path.join(args.output_dir, "distribution_overdraw.png"), dpi=150)
        plt.close(fig)

    print("Plots generated in:", args.output_dir)
    for fn in sorted(os.listdir(args.output_dir)):
        if fn.endswith(".png"):
            print("  -", fn)


if __name__ == "__main__":
    main()

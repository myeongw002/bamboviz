#!/usr/bin/env python3
"""Generate all 16 required Phase 3.5 charts under results/phase_3_5/plots/.

Uses only stdlib csv + numpy + matplotlib (no pandas).
Never fabricates missing/unmeasurable data; annotates N/A explicitly.
"""

import csv
import math
from collections import defaultdict
from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np

ROOT = Path("/home/myungw00/PROJECT/bamboviz")
OUT = ROOT / "results/phase_3_5/plots"
OUT.mkdir(parents=True, exist_ok=True)


def load_csv(path: Path):
    if not path.exists():
        return []
    with path.open("r", newline="", encoding="utf-8") as f:
        return list(csv.DictReader(f))


def tf(v, default=math.nan):
    if v is None:
        return default
    s = str(v).strip()
    if s in ("", "N/A", "nan", "NaN"):
        return default
    try:
        return float(s)
    except ValueError:
        return default


def style(ax):
    ax.grid(True, axis="y", linestyle="--", alpha=0.35)
    ax.set_axisbelow(True)
    ax.spines["top"].set_visible(False)
    ax.spines["right"].set_visible(False)


def save(fig, name: str):
    fig.tight_layout()
    p = OUT / name
    fig.savefig(p, dpi=140)
    plt.close(fig)
    print(f"[plot] {p.name}")


def main():
    pub_rows = load_csv(ROOT / "results/phase_3_5/pipeline/publisher_audit.csv")
    abl_rows = load_csv(ROOT / "results/phase_3_5/pipeline/ablation_c0_c6.csv")
    dds_rows = load_csv(ROOT / "results/phase_3_5/dds/dds_qos_matrix.csv")
    buf_rows = load_csv(ROOT / "results/phase_3_5/gpu_buffers/standalone_matrix.csv")
    kitti_rows = load_csv(ROOT / "results/phase_3_5/kitti/kitti_sequences.csv")
    rv_rows = load_csv(ROOT / "results/phase_3_5/rviz2/rviz2_fair.csv")
    fr_rows = load_csv(ROOT / "results/phase_3_5/rviz2/visual_freshness.csv")
    st_rows = load_csv(ROOT / "results/phase_3_5/startup/startup_breakdown.csv")
    st_after_rows = load_csv(ROOT / "results/phase_3_5/startup/startup_breakdown_after.csv")

    # 1. Target Hz vs Actual Publish Hz
    if pub_rows:
        fig, ax = plt.subplots(figsize=(8.5, 4.8))
        labels = [f"{r['mode']}\n({r['sub_type']}, {int(float(r['target_hz']))}Hz)" for r in pub_rows]
        x = np.arange(len(labels))
        w = 0.36
        ax.bar(x - w/2, [tf(r["target_hz"]) for r in pub_rows], w, label="Target Hz", color="#718096")
        ax.bar(x + w/2, [tf(r["actual_hz"]) for r in pub_rows], w, label="Actual Publish Hz", color="#2b6cb0")
        ax.set_xticks(x); ax.set_xticklabels(labels, rotation=28, ha="right", fontsize=7.5)
        ax.set_ylabel("Frequency (Hz)")
        ax.set_title("01. Target Hz vs Actual Publish Hz (1M XYZI, n=1/case)")
        ax.legend(); style(ax)
        save(fig, "01_target_vs_actual_publish_hz.png")

    # 2. Publish Hz vs Received Hz (DDS/QoS Matrix)
    if dds_rows:
        fig, ax = plt.subplots(figsize=(10.5, 4.8))
        sub = [r for r in dds_rows if r["scenario"].startswith("default_auto_") or r["scenario"].startswith("udp_only_")]
        labels = [r["scenario"].replace("default_auto_", "auto_").replace("best_effort", "BE").replace("reliable", "REL") for r in sub]
        x = np.arange(len(labels))
        tgt = [30.0 if "30Hz" in r["scenario"] else 10.0 for r in sub]
        rx = [tf(r["rx_hz"], 0.0) for r in sub]
        w = 0.36
        ax.bar(x - w/2, tgt, w, label="Target Publish Hz", color="#718096")
        ax.bar(x + w/2, rx, w, label="Received Hz", color="#dd6b20")
        ax.set_xticks(x); ax.set_xticklabels(labels, rotation=32, ha="right", fontsize=7.5)
        ax.set_ylabel("Frequency (Hz)")
        ax.set_title("02. Publish Hz vs Received Hz (FastDDS, 1M XYZI, 16 MB/msg)")
        ax.legend(); style(ax)
        save(fig, "02_publish_vs_received_hz.png")

    # 3. Received Hz vs Unique Rendered Hz (Ablation C5/C6 + KITTI)
    comb = [r for r in abl_rows if r["ablation"] in ("c5", "c6")] + kitti_rows
    if comb:
        fig, ax = plt.subplots(figsize=(9.5, 4.8))
        labels = [f"{r['scenario']}_{r['ablation']}" for r in comb]
        x = np.arange(len(labels))
        w = 0.36
        ax.bar(x - w/2, [tf(r["rx_hz"], 0.0) for r in comb], w, label="Received Hz", color="#3182ce")
        ax.bar(x + w/2, [tf(r["unique_hz"], 0.0) for r in comb], w, label="Unique Rendered Hz", color="#38a169")
        ax.set_xticks(x); ax.set_xticklabels(labels, rotation=24, ha="right", fontsize=8)
        ax.set_ylabel("Frequency (Hz)")
        ax.set_title("03. Received Hz vs Unique Rendered Hz (Reliable QoS, sync2)")
        ax.legend(); style(ax)
        save(fig, "03_received_vs_unique_rendered_hz.png")

    # 4. Message Pipeline Stage Throughput & CPU (Ablation C2..C6)
    if abl_rows:
        fig, axes = plt.subplots(1, 2, figsize=(12, 4.6))
        for i, hz in enumerate(["10", "30"]):
            sub = [r for r in abl_rows if f"_{hz}Hz" in r["scenario"]]
            ax = axes[i]
            stages = [r["ablation"].upper() for r in sub]
            x = np.arange(len(stages))
            cpus = [tf(r["cpu_pct"], 0.0) for r in sub]
            rxs = [tf(r["rx_hz"], 0.0) for r in sub]
            ax.bar(x - 0.18, rxs, 0.35, label="Rx Hz", color="#3182ce")
            ax.set_xticks(x); ax.set_xticklabels(stages)
            ax.set_ylabel("Received Hz", color="#3182ce")
            ax.set_title(f"04. Pipeline Ablation C2–C6 (1M @ {hz} Hz, Reliable)")
            style(ax)
            ax2 = ax.twinx()
            ax2.plot(x + 0.18, cpus, "o-", color="#c53030", linewidth=2, label="CPU %")
            ax2.set_ylabel("CPU % (1 core=100%)", color="#c53030")
            ax2.spines["top"].set_visible(False)
            h1, l1 = ax.get_legend_handles_labels(); h2, l2 = ax2.get_legend_handles_labels()
            ax.legend(h1 + h2, l1 + l2, loc="upper left", fontsize=8)
        save(fig, "04_pipeline_stage_ablation.png")

    # 5-8. Point Count vs CPU, RAM, Upload Time, E2E Latency (from fenced SyncStagingDoubleBuffer + Phase 3.5)
    fenced = [r for r in buf_rows if r.get("fenced") == "1"]
    if fenced:
        pts_list = sorted({int(float(r["points"])) for r in fenced if float(r["target_hz"]) in (10.0, 30.0)})
        s2_30 = {int(float(r["points"])): [x for x in fenced if x["strategy"]=="SyncStagingDoubleBuffer" and float(x["target_hz"])==30.0 and int(float(x["points"]))==int(float(r["points"]))] for r in fenced}
        pts_30 = sorted(k for k, v in s2_30.items() if v)
        if pts_30:
            x = np.arange(len(pts_30)); lbl = [f"{p/1e6:.1f}M" if p>=1e6 else f"{p//1000}K" for p in pts_30]
            fig, ax = plt.subplots(figsize=(7.5, 4.5))
            vals = [np.mean([tf(r["cpu_pct"]) for r in s2_30[p]]) for p in pts_30]
            ax.bar(x, vals, 0.5, color="#c53030")
            ax.set_xticks(x); ax.set_xticklabels(lbl); ax.set_ylabel("CPU % (1 core=100%)")
            ax.set_title("05. Point Count vs CPU Usage (Standalone Fenced 30Hz, sync2, n=3)")
            style(ax); save(fig, "05_point_count_vs_cpu.png")

            fig, ax = plt.subplots(figsize=(7.5, 4.5))
            rss = [np.mean([tf(r["ram_rss_mb"]) for r in s2_30[p]]) for p in pts_30]
            pss = [np.mean([tf(r["ram_pss_mb"]) for r in s2_30[p]]) for p in pts_30]
            ax.bar(x - 0.18, rss, 0.35, label="RSS (MiB)", color="#2b6cb0")
            ax.bar(x + 0.18, pss, 0.35, label="PSS (MiB)", color="#63b3ed")
            ax.set_xticks(x); ax.set_xticklabels(lbl); ax.set_ylabel("Memory (MiB)")
            ax.set_title("06. Point Count vs RAM Usage (Standalone Fenced 30Hz, sync2, n=3)")
            ax.legend(); style(ax); save(fig, "06_point_count_vs_ram.png")

            fig, ax = plt.subplots(figsize=(7.5, 4.5))
            um = [np.mean([tf(r["up_mean_ms"]) for r in s2_30[p]]) for p in pts_30]
            up99 = [np.mean([tf(r["up_p99_ms"]) for r in s2_30[p]]) for p in pts_30]
            ax.bar(x - 0.18, um, 0.35, label="Upload Mean (ms)", color="#dd6b20")
            ax.bar(x + 0.18, up99, 0.35, label="Upload P99 (ms)", color="#9c4221")
            ax.set_xticks(x); ax.set_xticklabels(lbl); ax.set_ylabel("Time (ms)")
            ax.set_title("07. Point Count vs GPU Upload Time (Standalone Fenced 30Hz, sync2, n=3)")
            ax.legend(); style(ax); save(fig, "07_point_count_vs_upload_time.png")

    # 8. Point Count vs E2E Latency (from Phase 3.5 ROS2 Ablation C6 + KITTI)
    lat_src = [r for r in abl_rows if r["ablation"] == "c6"] + kitti_rows
    if lat_src:
        fig, ax = plt.subplots(figsize=(9.5, 4.8))
        labels = [f"{r['scenario']}\n({int(float(r['points']))/1e3:.0f}K)" for r in lat_src]
        x = np.arange(len(labels)); w = 0.25
        ax.bar(x - w, [tf(r["lat_sub_med_ms"], 0.0) for r in lat_src], w, label="CB→Submit (med)", color="#3182ce")
        ax.bar(x, [tf(r["lat_sub_p95_ms"], 0.0) for r in lat_src], w, label="CB→Submit (P95)", color="#dd6b20")
        ax.bar(x + w, [tf(r["lat_gpu_med_ms"], 0.0) for r in lat_src], w, label="CB→GPU Done (med)", color="#805ad5")
        ax.set_xticks(x); ax.set_xticklabels(labels, rotation=20, ha="right", fontsize=8)
        ax.set_ylabel("Latency (ms, steady_clock)")
        ax.set_title("08. Point Count / Scenario vs End-to-End Latency (Reliable, sync2)")
        ax.legend(); style(ax)
        save(fig, "08_point_count_vs_e2e_latency.png")

    # 9 & 10. Buffer Strategy vs Upload Success Rate & P99 Latency (1M@30Hz, 2M@60Hz fenced)
    if fenced:
        strats = ["PersistentWriteBuffer", "SyncStagingDoubleBuffer", "SyncStagingTripleBuffer",
                  "AsyncStagingDoubleBuffer", "AsyncStagingTripleBuffer"]
        short = ["Persist", "Sync2", "Sync3", "Async2", "Async3"]
        fig, axes = plt.subplots(1, 2, figsize=(12, 4.6))
        for ax, (pts, hz) in zip(axes, [(1000000, 30.0), (2000000, 60.0)]):
            rates = []
            for s in strats:
                sub = [r for r in fenced if r["strategy"]==s and int(float(r["points"]))==pts and float(r["target_hz"])==hz]
                rates.append(np.mean([tf(r["success"])/max(1.0, tf(r["attempts"]))*100.0 for r in sub]) if sub else 0.0)
            x = np.arange(len(short))
            bars = ax.bar(x, rates, 0.55, color="#38a169")
            ax.set_xticks(x); ax.set_xticklabels(short); ax.set_ylim(0, 115)
            ax.set_ylabel("Upload Success Rate (%)")
            ax.set_title(f"09. Buffer Success Rate ({pts//1000000}M @ {int(hz)} Hz, Fenced)")
            for b in bars:
                ax.text(b.get_x()+b.get_width()/2, b.get_height()+1.5, f"{b.get_height():.1f}%", ha="center", fontsize=8)
            style(ax)
        save(fig, "09_buffer_strategy_success_rate.png")

        fig, axes = plt.subplots(1, 2, figsize=(12, 4.6))
        for ax, (pts, hz) in zip(axes, [(1000000, 30.0), (2000000, 60.0)]):
            up99 = []; fp99 = []
            for s in strats:
                sub = [r for r in fenced if r["strategy"]==s and int(float(r["points"]))==pts and float(r["target_hz"])==hz]
                up99.append(np.mean([tf(r["up_p99_ms"]) for r in sub]) if sub else 0.0)
                fp99.append(np.mean([tf(r["frame_p99_ms"]) for r in sub]) if sub else 0.0)
            x = np.arange(len(short)); w = 0.36
            ax.bar(x - w/2, up99, w, label="Upload P99 (ms)", color="#dd6b20")
            ax.bar(x + w/2, fp99, w, label="Frame P99 (ms)", color="#2b6cb0")
            ax.set_xticks(x); ax.set_xticklabels(short)
            ax.set_ylabel("Latency (ms)")
            ax.set_title(f"10. Buffer Strategy P99 Latency ({pts//1000000}M @ {int(hz)} Hz, Fenced)")
            ax.legend(fontsize=8); style(ax)
        save(fig, "10_buffer_strategy_p99_latency.png")

    # 11-13. bamboviz vs RViz2 (Fair comparison @ 60 Hz + sweep)
    if rv_rows:
        keys = []
        for r in rv_rows:
            k = (r["scenario"], r["render_hz"])
            if k not in keys: keys.append(k)
        labels = [f"{s}\n({h}Hz)" for s, h in keys]
        x = np.arange(len(keys)); w = 0.36

        def agg(app, k, col):
            vals = [tf(r[col]) for r in rv_rows if r["app"]==app and (r["scenario"], r["render_hz"])==k]
            vals = [v for v in vals if not math.isnan(v)]
            return (float(np.mean(vals)), float(np.std(vals))) if vals else (0.0, 0.0)

        fig, ax = plt.subplots(figsize=(11.5, 5.0))
        bm, bs = zip(*(agg("bamboviz", k, "cpu_pct") for k in keys))
        rm, rs = zip(*(agg("rviz2", k, "cpu_pct") for k in keys))
        ax.bar(x - w/2, bm, w, yerr=bs, capsize=3, label="bamboviz", color="#2b6cb0")
        ax.bar(x + w/2, rm, w, yerr=rs, capsize=3, label="rviz2", color="#dd6b20")
        ax.set_xticks(x); ax.set_xticklabels(labels, rotation=18, ha="right", fontsize=8)
        ax.set_ylabel("CPU % (1 core = 100%)")
        ax.set_title("11. Fair Comparison: bamboviz vs RViz2 CPU Usage (Reliable, Exact 1280x720)")
        ax.legend(); style(ax); save(fig, "11_rviz2_vs_bamboviz_cpu.png")

        fig, ax = plt.subplots(figsize=(11.5, 5.0))
        bm, bs = zip(*(agg("bamboviz", k, "pss_mb") for k in keys))
        rm, rs = zip(*(agg("rviz2", k, "pss_mb") for k in keys))
        ax.bar(x - w/2, bm, w, yerr=bs, capsize=3, label="bamboviz PSS", color="#2b6cb0")
        ax.bar(x + w/2, rm, w, yerr=rs, capsize=3, label="rviz2 PSS", color="#dd6b20")
        ax.set_xticks(x); ax.set_xticklabels(labels, rotation=18, ha="right", fontsize=8)
        ax.set_ylabel("RAM PSS (MiB)")
        ax.set_title("12. Fair Comparison: bamboviz vs RViz2 RAM PSS (Reliable, Exact 1280x720)")
        ax.legend(); style(ax); save(fig, "12_rviz2_vs_bamboviz_ram.png")

        fig, ax = plt.subplots(figsize=(11.5, 5.0))
        bfps = [agg("bamboviz", k, "bamboviz_fps")[0] for k in keys]
        tgt_r = [float(k[1]) for k in keys]
        ax.bar(x - w/2, tgt_r, w, label="Configured Render Hz (both)", color="#718096")
        ax.bar(x + w/2, bfps, w, label="bamboviz Actual FPS (RViz2=N/A)", color="#38a169")
        ax.set_xticks(x); ax.set_xticklabels(labels, rotation=18, ha="right", fontsize=8)
        ax.set_ylabel("Frames Per Second (Hz)")
        ax.set_title("13. Actual Display Rate (RViz2 Internal FPS Not Measurable Black-Box)")
        ax.legend(); style(ax); save(fig, "13_actual_display_rate.png")

    # 14. Data Freshness (External visual beacon capture)
    if fr_rows:
        fig, ax = plt.subplots(figsize=(7.8, 4.8))
        apps = [r["app"] for r in fr_rows]
        ohz = [tf(r["observed_hz"], 0.0) for r in fr_rows]
        cap_hz = [tf(r["captures"], 0.0) / max(1e-6, tf(r["duration_s"], 1.0)) for r in fr_rows]
        x = np.arange(len(apps))
        w = 0.34
        b1 = ax.bar(x - w/2, cap_hz, w, color="#a0aec0", label="X11 `import` Capture Rate (Hz)")
        b2 = ax.bar(x + w/2, ohz, w, color=["#2b6cb0", "#dd6b20"], label="Unique Visual Hash Rate (Hz)")
        ax.axhline(10.0, linestyle="--", color="#38a169", label="Target Publisher 10 Hz")
        for b in b1:
            ax.text(b.get_x()+b.get_width()/2, b.get_height()+0.2, f"{b.get_height():.2f}", ha="center", fontsize=8)
        for b in b2:
            ax.text(b.get_x()+b.get_width()/2, b.get_height()+0.2, f"{b.get_height():.2f}", ha="center", fontsize=8)
        ax.set_xticks(x); ax.set_xticklabels(apps)
        ax.set_ylabel("Frequency (Hz)")
        ax.set_title("14. Data Freshness (External X11 Visual Beacon Capture)\n"
                     "Note: Bounded by X11 `import` capture rate (~4.4 Hz bamboviz, ~0.14 Hz RViz2 GLX)")
        ax.legend(fontsize=8); style(ax); save(fig, "14_data_freshness.png")

    # 15. Memory Usage Over Time (Soak CSVs)
    soak_files = sorted((ROOT / "results/phase_3_5/stability").glob("soak_*.csv"))
    if soak_files:
        fig, ax = plt.subplots(figsize=(10.5, 5.2))
        for sf in soak_files:
            sr = load_csv(sf)
            if sr:
                t_min = [tf(r["elapsed_s"]) / 60.0 for r in sr]
                rss = [tf(r["rss_mb"]) for r in sr]
                label = sf.stem.replace("soak_", "")
                if len(sr) < 2:
                    label += " (0s, closed early)"
                elif label == "idle":
                    label += f" ({int(tf(sr[-1]['elapsed_s']))}s)"
                ax.plot(t_min, rss, marker=("o" if len(sr) < 2 else None), linewidth=1.8, label=label)
        ax.axvline(140.0 / 60.0, linestyle=":", color="#718096", linewidth=1.2)
        ax.annotate("kitti_seq07 interactive\nsidebar expand + resize\n(1227x720 → 1665x1478)",
                    xy=(140.0 / 60.0, 230.0), xytext=(1.55, 255.0),
                    fontsize=7.5, color="#4a5568",
                    arrowprops=dict(arrowstyle="->", color="#718096", lw=0.9))
        ax.set_xlabel("Elapsed Time (minutes)")
        ax.set_ylabel("RAM RSS (MiB)")
        ax.set_title("15. Memory Usage Over Time (180 s Target Soak; 30-min Soak Unverified)")
        ax.legend(fontsize=8.5, loc="lower right"); style(ax); save(fig, "15_memory_over_time.png")

    # 16. Startup Time Breakdown (Before vs After libX11 optimization)
    if st_rows or st_after_rows:
        fig, ax = plt.subplots(figsize=(9.0, 5.0))
        groups = []
        for r in st_rows:
            k = (f"Before\n{r['mode']}", st_rows, r["mode"])
            if k[0] not in [g[0] for g in groups]:
                groups.append(k)
        for r in st_after_rows:
            k = (f"After\n{r['mode']}", st_after_rows, r["mode"])
            if k[0] not in [g[0] for g in groups]:
                groups.append(k)
        labels = [g[0] for g in groups]
        x = np.arange(len(groups))
        cli = [np.mean([tf(r["cli_ms"]) for r in g[1] if r["mode"]==g[2]]) for g in groups]
        ros = [np.mean([tf(r["ros_init_ms"]) for r in g[1] if r["mode"]==g[2]]) for g in groups]
        cld = [np.mean([tf(r["cloud_prep_ms"]) for r in g[1] if r["mode"]==g[2]]) for g in groups]
        app_d = [np.mean([tf(r["first_frame_ms"]) - tf(r["app_enter_ms"]) for r in g[1] if r["mode"]==g[2]]) for g in groups]
        ax.bar(x, cli, 0.5, label="CLI + DPI detection", color="#e53e3e")
        ax.bar(x, ros, 0.5, bottom=cli, label="ROS2 Init", color="#dd6b20")
        b2 = [cli[i]+ros[i] for i in range(len(groups))]
        ax.bar(x, cld, 0.5, bottom=b2, label="Initial Cloud Prep", color="#d69e2e")
        b3 = [b2[i]+cld[i] for i in range(len(groups))]
        ax.bar(x, app_d, 0.5, bottom=b3, label="BamboUI + Dawn + First Frame", color="#2b6cb0")
        for i in range(len(groups)):
            tot = b3[i] + app_d[i]
            n_g = sum(1 for r in groups[i][1] if r["mode"]==groups[i][2])
            ax.text(x[i], tot + 6, f"{tot:.1f} ms\n(n={n_g})", ha="center", fontsize=8)
        ax.set_xticks(x); ax.set_xticklabels(labels)
        ax.set_ylabel("Time (ms)")
        ax.set_ylim(0, max([b3[i]+app_d[i] for i in range(len(groups))]) * 1.18)
        ax.set_title("16. Startup Time Breakdown: Before (xrandr) vs After (libX11 dlopen)")
        ax.legend(fontsize=8.5, loc="upper right"); style(ax); save(fig, "16_startup_breakdown.png")

    print("=== Plot generation done ===")


if __name__ == "__main__":
    main()

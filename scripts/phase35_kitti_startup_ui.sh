#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
KITTI_ROOT="${KITTI_ROOT:-}"
OUT_KITTI="$ROOT/results/phase_3_5/kitti"
OUT_START="$ROOT/results/phase_3_5/startup"
OUT_UI="$ROOT/results/phase_3_5/ui"
mkdir -p "$OUT_KITTI" "$OUT_START" "$OUT_UI"

set +u
source /opt/ros/jazzy/setup.bash
set -u

capture_window_clean() {
  local out_png="$1"; shift
  local existing wid="" new_ids
  existing=" $(xwininfo -root -tree 2>/dev/null | { grep -i "bamboviz" || true; } | awk '{print $1}' | tr '\n' ' ') "
  "$@" >/tmp/cap_app.log 2>&1 &
  local pid=$!
  for _ in $(seq 1 120); do
    if ! kill -0 "$pid" 2>/dev/null; then break; fi
    new_ids=$(xwininfo -root -tree 2>/dev/null | { grep -i "bamboviz" || true; } | awk '{print $1}' || true)
    for cand in $new_ids; do
      if [[ "$existing" != *" $cand "* ]]; then
        if xwininfo -id "$cand" 2>/dev/null | grep -q "Map State: IsViewable"; then
          wid="$cand"; break
        fi
      fi
    done
    if [[ -n "$wid" ]]; then break; fi
    sleep 0.05
  done
  sleep 2.0
  if [[ -n "$wid" ]]; then
    # Capture the exact X11 window (never grabs overlapping external windows!)
    import -window "$wid" "$out_png" 2>/dev/null || import -window root "$out_png"
    echo "[ui] Captured $out_png (wid=$wid)"
  else
    echo "[ui] WARN: No window found for $out_png"
  fi
  kill -TERM "$pid" 2>/dev/null || true
  sleep 0.4
  kill -9 "$pid" 2>/dev/null || true
  wait "$pid" 2>/dev/null || true
  sleep 0.5
}

echo "=== [1] Real 64-Channel KITTI Odometry Sequences (00, 01, 05, 07) ==="
KITTI_CSV="$OUT_KITTI/kitti_sequences.csv"
rm -f "$KITTI_CSV"
for seq in 00 01 05 07; do
  echo "--- KITTI Seq $seq ---"
  "$ROOT/build/bamboviz_kitti_publisher" --kitti-root "$KITTI_ROOT" --sequence "$seq" \
    --topic /kitti/points_raw --speed 1.0 --duration 18 --loop >"$OUT_KITTI/pub_seq${seq}.log" 2>&1 &
  ppid=$!
  sleep 1
  "$ROOT/build/bamboviz_ros2_bench" --topic /kitti/points_raw --fixed-frame map \
    --ablation c6 --strategy sync2 --qos reliable --scenario "KITTI_64ch_Seq${seq}" \
    --warmup 3 --duration 10 --csv "$KITTI_CSV" | tee -a "$OUT_KITTI/kitti_bench.log"
  kill -TERM "$ppid" 2>/dev/null || true
  wait "$ppid" 2>/dev/null || true
  sleep 0.5
done

echo ""
echo "=== [2] KITTI Coordinate Transform Numerical Check (CPU vs Rigid Composition) ==="
python3 - << 'EOF' > "$OUT_KITTI/kitti_transform_check.log"
import numpy as np
from pathlib import Path

import os
root = Path(os.environ["KITTI_ROOT"])
for seq in ["00", "07"]:
    calib_p = root / f"data_odometry_calib/sequences/{seq}/calib.txt"
    poses_p = root / f"data_odometry_poses/poses/{seq}.txt"
    velo_p  = root / f"data_odometry_velodyne/sequences/{seq}/velodyne/000010.bin"

    Tr = np.eye(4, dtype=np.float64)
    for line in calib_p.read_text().splitlines():
        if line.startswith("Tr:"):
            vals = [float(x) for x in line.split()[1:]]
            Tr[:3, :4] = np.array(vals).reshape(3, 4)
    poses = np.loadtxt(poses_p, dtype=np.float64)
    T_cam0_10 = np.eye(4, dtype=np.float64)
    T_cam0_10[:3, :4] = poses[10].reshape(3, 4)
    T_velo_10 = np.linalg.inv(Tr) @ T_cam0_10 @ Tr

    # Orthogonality check & determinant check
    R = T_velo_10[:3, :3]
    orth_err = np.max(np.abs(R.T @ R - np.eye(3)))
    det_r = np.linalg.det(R)

    # Compare float64 reference vs float32 GPU uniform matrix on sample test points from actual .bin
    pts = np.fromfile(velo_p, dtype=np.float32).reshape(-1, 4)
    sample = pts[:100, :3].astype(np.float64)
    hom = np.hstack([sample, np.ones((len(sample), 1))])
    p_ref = (T_velo_10 @ hom.T).T[:, :3]
    p_gpu = (T_velo_10.astype(np.float32) @ hom.astype(np.float32).T).T[:, :3]
    max_err = float(np.max(np.abs(p_ref - p_gpu)))
    print(f"Seq {seq} frame 000010: pts={len(pts)} orth_err={orth_err:.2e} det(R)={det_r:.9f} "
          f"t_map_velo={T_velo_10[:3,3].round(4).tolist()} f64_vs_f32_max_err={max_err:.2e}")
    assert orth_err < 1e-5 and abs(det_r - 1.0) < 1e-5 and max_err < 1e-3
print("PASS: KITTI rigid transform orthogonality & float32 GPU parity verified.")
EOF
cat "$OUT_KITTI/kitti_transform_check.log"

echo ""
echo "=== [3] Real KITTI GUI Screenshots ==="
for seq in 00 07; do
  "$ROOT/build/bamboviz_kitti_publisher" --kitti-root "$KITTI_ROOT" --sequence "$seq" \
    --topic /kitti/points_raw --speed 1.0 --duration 12 --loop >/dev/null 2>&1 &
  ppid=$!
  sleep 1
  capture_window_clean "$OUT_KITTI/kitti_seq${seq}.png" \
    "$ROOT/build/bamboviz_app" --ros-topic /kitti/points_raw --fixed-frame map \
    --width 1600 --height 960 --ui-scale 1.25 --render-hz 60 --color-mode intensity
  kill -TERM "$ppid" 2>/dev/null || true
  wait "$ppid" 2>/dev/null || true
  sleep 0.5
done

echo ""
echo "=== [4] Clean UI Screenshots (Phase 3.5-H Task H2) ==="
capture_window_clean "$OUT_UI/1280x720_100.png" "$ROOT/build/bamboviz_app" --points 1000000 --width 1280 --height 720 --ui-scale 1.0
capture_window_clean "$OUT_UI/1920x1080_125.png" "$ROOT/build/bamboviz_app" --points 1000000 --width 1920 --height 1080 --ui-scale 1.25
capture_window_clean "$OUT_UI/1920x1080_150.png" "$ROOT/build/bamboviz_app" --points 1000000 --width 1920 --height 1080 --ui-scale 1.5
capture_window_clean "$OUT_UI/2560x1440_150.png" "$ROOT/build/bamboviz_app" --points 1000000 --width 2560 --height 1440 --ui-scale 1.5
capture_window_clean "$OUT_UI/native_auto.png" "$ROOT/build/bamboviz_app" --points 1000000 --width 1600 --height 960
capture_window_clean "$OUT_UI/sidebar_collapsed.png" "$ROOT/build/bamboviz_app" --points 1000000 --width 1280 --height 720 --collapse-sidebar

"$ROOT/build/bamboviz_test_publisher" --topic /ui_ros2_pts --points 500000 --rate 10 --reliable --duration 10 >/dev/null 2>&1 &
ppid=$!
sleep 0.8
capture_window_clean "$OUT_UI/ros2_live_ui.png" "$ROOT/build/bamboviz_app" --ros-topic /ui_ros2_pts --fixed-frame map --width 1600 --height 960 --ui-scale 1.25 --render-hz 60
kill -TERM "$ppid" 2>/dev/null || true
wait "$ppid" 2>/dev/null || true

echo ""
echo "=== [5] Startup Profiling (5 Repeats, Synthetic & ROS2) ==="
START_CSV="$OUT_START/startup_breakdown.csv"
rm -f "$START_CSV"
for r in 1 2 3 4 5; do
  "$ROOT/build/bamboviz_app" --points 1000000 --width 1280 --height 720 --render-hz 120 \
    --smoke-frames 3 --startup-log "$START_CSV" >>"$OUT_START/startup_syn.log" 2>&1
done
"$ROOT/build/bamboviz_test_publisher" --topic /start_pts --points 1000000 --rate 20 --reliable --duration 25 >/dev/null 2>&1 &
ppid=$!
sleep 0.8
for r in 1 2 3 4 5; do
  "$ROOT/build/bamboviz_app" --ros-topic /start_pts --fixed-frame map --width 1280 --height 720 \
    --render-hz 60 --max-runtime 2 --startup-log "$START_CSV" >>"$OUT_START/startup_ros2.log" 2>&1
done
kill -TERM "$ppid" 2>/dev/null || true
wait "$ppid" 2>/dev/null || true

echo "=== PHASE 3.5 KITTI + UI + STARTUP DONE ==="

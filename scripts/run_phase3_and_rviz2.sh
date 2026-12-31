#!/usr/bin/env bash
set -euo pipefail

ROOT=/home/myungw00/PROJECT/bamboviz
set +u
source /opt/ros/jazzy/setup.bash
set -u

MODE="${1:-all}"
mkdir -p "$ROOT/results/phase_3" "$ROOT/results/rviz2_comparison"
if [[ "$MODE" == "all" ]]; then
  rm -f "$ROOT/results/phase_3/ros2_bench.csv" "$ROOT/results/rviz2_comparison/rviz2_vs_bamboviz.csv"
elif [[ "$MODE" == "fix" ]]; then
  # Preserve the 6 valid Phase 3 rows and drop only any old Static_5M / Static_2M row.
  if [[ -f "$ROOT/results/phase_3/ros2_bench.csv" ]]; then
    grep -vE '^(Static_5M|Static_2M),' "$ROOT/results/phase_3/ros2_bench.csv" > "$ROOT/results/phase_3/ros2_bench.csv.tmp"
    mv "$ROOT/results/phase_3/ros2_bench.csv.tmp" "$ROOT/results/phase_3/ros2_bench.csv"
  fi
  rm -f "$ROOT/results/rviz2_comparison/rviz2_vs_bamboviz.csv"
  rm -f /tmp/cmp_pub_*.log /tmp/cmp_rviz2_*.log /tmp/cmp_bamboviz_*.log
fi

KITTI_BIN="/home/myungw00/PROJECT/kitti_tracking_vlp16/data/reconstructed_scenes/0000/000100/scene_combined.bin"

run_ros2_scenario() {
  local name="$1"; local pts="$2"; local rate="$3"; local extra="$4"; local dur="${5:-10}"; local warmup="${6:-3}"; local presleep="${7:-1}"
  echo "=== Phase 3 Scenario: $name ==="
  "$ROOT/build/bamboviz_test_publisher" --topic /points_raw --points "$pts" --rate "$rate" $extra --duration "$((dur + warmup + presleep + 8))" >/tmp/pub_${name}.log 2>&1 &
  local ppid=$!
  sleep "$presleep"
  "$ROOT/build/bamboviz_ros2_bench" --topic /points_raw --fixed-frame map --scenario "$name" \
    --warmup "$warmup" --duration "$dur" --csv "$ROOT/results/phase_3/ros2_bench.csv"
  kill "$ppid" 2>/dev/null || true
  wait "$ppid" 2>/dev/null || true
}

if [[ "$MODE" == "all" ]]; then
  if [[ -f "$KITTI_BIN" ]]; then
    run_ros2_scenario "KITTI_RealScan_10Hz" 100000 10 "--kitti-bin $KITTI_BIN" 8
  fi
  run_ros2_scenario "Synthetic_100K_10Hz" 100000 10 "" 8
  run_ros2_scenario "Synthetic_500K_10Hz" 500000 10 "" 8
  run_ros2_scenario "Synthetic_1M_10Hz" 1000000 10 "" 10
  run_ros2_scenario "Synthetic_1M_30Hz" 1000000 30 "" 10
  run_ros2_scenario "Static_2M" 2000000 0.5 "--static-tf --reliable" 10 4 2
  run_ros2_scenario "Overload_2M_60Hz" 2000000 60 "" 8
elif [[ "$MODE" == "fix" ]]; then
  run_ros2_scenario "Static_2M" 2000000 0.5 "--static-tf --reliable" 10 4 2
fi

# Generate minimal RViz2 config (clean-room: public .rviz YAML format only)
RVIZ_CFG="$ROOT/results/rviz2_comparison/bamboviz_cmp.rviz"
cat > "$RVIZ_CFG" << 'EOF'
Panels:
  - Class: rviz_common/Displays
    Name: Displays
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
      Enabled: true
      Name: PointCloud2
      Position Transformer: XYZ
      Selectable: false
      Size (Pixels): 1
      Size (m): 0.02
      Style: Points
      Topic:
        Depth: 5
        Durability Policy: Volatile
        History Policy: Keep Last
        Reliability Policy: Reliable
        Value: /points_raw
      Use Fixed Frame: true
      Use rainbow: true
      Value: true
  Global Options:
    Background Color: 19; 22; 27
    Fixed Frame: map
    Frame Rate: 120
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
EOF

OUT_CSV="$ROOT/results/rviz2_comparison/rviz2_vs_bamboviz.csv"
echo "app,scenario,run,startup_window_ms,cpu_pct,ram_rss_mb,ram_pss_mb,sys_gpu_util_pct,sys_vram_used_mb,display_fps,msg_latency_ms" > "$OUT_CSV"

measure_app() {
  local app="$1"; local scen="$2"; local run="$3"; local warmup="$4"; local dur="$5"; shift 5
  local t0_ms t1_ms wid="" pattern existing new_ids
  if [[ "$app" == "rviz2" ]]; then
    pattern="rviz"
  else
    pattern="bamboviz"
  fi
  existing=" $(xwininfo -root -tree 2>/dev/null | { grep -i "$pattern" || true; } | awk '{print $1}' | tr '\n' ' ') "

  t0_ms=$(date +%s%3N)
  "$@" >"/tmp/cmp_${app}_${scen}_r${run}.log" 2>&1 &
  local pid=$!
  # Poll for a NEW mapped (IsViewable) window matching the app name.
  for _ in $(seq 1 160); do
    if ! kill -0 "$pid" 2>/dev/null; then break; fi
    new_ids=$(xwininfo -root -tree 2>/dev/null | { grep -i "$pattern" || true; } | awk '{print $1}' || true)
    for cand in $new_ids; do
      if [[ "$existing" != *" $cand "* ]]; then
        if xwininfo -id "$cand" 2>/dev/null | grep -q "Map State: IsViewable"; then
          wid="$cand"
          break
        fi
      fi
    done
    if [[ -n "$wid" ]]; then break; fi
    sleep 0.05
  done
  t1_ms=$(date +%s%3N)
  local startup_ms=$((t1_ms - t0_ms))

  sleep "$warmup"
  local clk_tck
  clk_tck=$(getconf CLK_TCK)
  local c1 c2 rss pss gpu_u vram
  c1=$(awk '{print $14+$15}' "/proc/$pid/stat" 2>/dev/null || echo 0)
  sleep "$dur"
  c2=$(awk '{print $14+$15}' "/proc/$pid/stat" 2>/dev/null || echo 0)
  rss=$(awk '/^VmRSS:/ {printf "%.1f", $2/1024.0}' "/proc/$pid/status" 2>/dev/null || echo 0)
  pss=$(awk '/^Pss:/ {printf "%.1f", $2/1024.0}' "/proc/$pid/smaps_rollup" 2>/dev/null || echo 0)
  read -r gpu_u vram <<< "$(nvidia-smi --query-gpu=utilization.gpu,memory.used --format=csv,noheader,nounits 2>/dev/null | tr -d ',' || echo "-1 -1")"

  local cpu_pct
  cpu_pct=$(python3 -c "print(f'{(($c2-$c1)/$clk_tck)/$dur*100.0:.2f}')")

  kill "$pid" 2>/dev/null || true
  sleep 0.4
  kill -9 "$pid" 2>/dev/null || true
  wait "$pid" 2>/dev/null || true
  sleep 1.0

  echo "$app,$scen,$run,$startup_ms,$cpu_pct,$rss,$pss,$gpu_u,$vram,N/A,N/A" >> "$OUT_CSV"
  echo "[cmp] $app $scen r$run: startup=${startup_ms}ms cpu=${cpu_pct}% rss=${rss}MiB pss=${pss}MiB gpu=${gpu_u}% vram=${vram}MiB"
}

run_cmp_scenario() {
  local scen="$1"; local pts="$2"; local rate="$3"; local use_pub="$4"
  local ppid=""
  if [[ "$use_pub" == "1" ]]; then
    "$ROOT/build/bamboviz_test_publisher" --topic /points_raw --points "$pts" --rate "$rate" --static-tf --reliable >/tmp/cmp_pub_${scen}.log 2>&1 &
    ppid=$!
    sleep 1
  fi
  for r in 1 2 3; do
    if [[ "$r" == "1" || "$r" == "3" ]]; then
      if [[ "$use_pub" == "1" ]]; then
        measure_app bamboviz "$scen" "$r" 5 15 "$ROOT/build/bamboviz_app" --ros-topic /points_raw --fixed-frame map --width 1280 --height 720 --collapse-sidebar
      else
        measure_app bamboviz "$scen" "$r" 5 15 "$ROOT/build/bamboviz_app" --points 0 --width 1280 --height 720 --collapse-sidebar
      fi
      measure_app rviz2 "$scen" "$r" 5 15 rviz2 -d "$RVIZ_CFG"
    else
      # Alternate order on run 2 to reduce thermal/OS bias
      measure_app rviz2 "$scen" "$r" 5 15 rviz2 -d "$RVIZ_CFG"
      if [[ "$use_pub" == "1" ]]; then
        measure_app bamboviz "$scen" "$r" 5 15 "$ROOT/build/bamboviz_app" --ros-topic /points_raw --fixed-frame map --width 1280 --height 720 --collapse-sidebar
      else
        measure_app bamboviz "$scen" "$r" 5 15 "$ROOT/build/bamboviz_app" --points 0 --width 1280 --height 720 --collapse-sidebar
      fi
    fi
  done
  if [[ -n "$ppid" ]]; then
    kill "$ppid" 2>/dev/null || true
    wait "$ppid" 2>/dev/null || true
  fi
}

run_cmp_scenario "Idle" 0 0 0
run_cmp_scenario "Static_1M" 1000000 0.2 1
run_cmp_scenario "Dynamic_1M_10Hz" 1000000 10 1
run_cmp_scenario "Dynamic_1M_30Hz" 1000000 30 1

echo "=== ALL PHASE 3 & RVIZ2 BENCHMARKS DONE ==="

#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
KITTI_ROOT="${KITTI_ROOT:-}"
OUT_RV="$ROOT/results/phase_3_5/rviz2"
OUT_LOG="$ROOT/results/phase_3_5/logs"
mkdir -p "$OUT_RV" "$OUT_LOG"

set +u
source /opt/ros/jazzy/setup.bash
set -u

REPEATS="${1:-5}"
WARMUP="${2:-5}"
DUR="${3:-30}"

make_rviz_cfg() {
  local path="$1"; local topic="$2"; local frame_rate="$3"; local durability="${4:-Volatile}"
  cat > "$path" << EOF
Panels: []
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
        Durability Policy: ${durability}
        History Policy: Keep Last
        Reliability Policy: Reliable
        Value: ${topic}
      Use Fixed Frame: true
      Use rainbow: true
      Value: true
  Global Options:
    Background Color: 19; 22; 27
    Fixed Frame: map
    Frame Rate: ${frame_rate}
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
EOF
}

OUT_CSV="$OUT_RV/rviz2_fair.csv"
echo "app,scenario,render_hz,run,startup_win_ms,actual_vp,cpu_pct,rss_mb,pss_mb,peak_rss_mb,pub_cpu_pct,sys_gpu_pct,sys_vram_mb,proc_vram_mb,bamboviz_fps,bamboviz_rx_count,bamboviz_unique_rendered,bamboviz_busy_skips" > "$OUT_CSV"

measure_one() {
  local app="$1"; local scen="$2"; local rhz="$3"; local run="$4"; local pub_pid="$5"; local bstats="$6"; shift 6
  local pattern existing wid="" t0 t1 startup_ms
  if [[ "$app" == "rviz2" ]]; then pattern="rviz"; else pattern="bamboviz"; fi
  existing=" $(xwininfo -root -tree 2>/dev/null | { grep -i "$pattern" || true; } | awk '{print $1}' | tr '\n' ' ') "
  local logf="$OUT_LOG/fair_${app}_${scen}_${rhz}hz_r${run}.log"
  t0=$(date +%s%3N)
  "$@" >"$logf" 2>&1 &
  local pid=$!
  for _ in $(seq 1 160); do
    if ! kill -0 "$pid" 2>/dev/null; then break; fi
    local new_ids; new_ids=$(xwininfo -root -tree 2>/dev/null | { grep -i "$pattern" || true; } | awk '{print $1}' || true)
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
  t1=$(date +%s%3N)
  startup_ms=$((t1 - t0))

  sleep "$WARMUP"
  local clk; clk=$(getconf CLK_TCK)
  local c1 c2 pc1 pc2 rss pss peak gpu_u vram pvram
  c1=$(awk '{print $14+$15}' "/proc/$pid/stat" 2>/dev/null || echo 0)
  pc1=0; [[ -n "$pub_pid" ]] && pc1=$(awk '{print $14+$15}' "/proc/$pub_pid/stat" 2>/dev/null || echo 0)
  sleep "$DUR"
  c2=$(awk '{print $14+$15}' "/proc/$pid/stat" 2>/dev/null || echo 0)
  pc2=0; [[ -n "$pub_pid" ]] && pc2=$(awk '{print $14+$15}' "/proc/$pub_pid/stat" 2>/dev/null || echo 0)
  rss=$(awk '/^VmRSS:/ {printf "%.1f", $2/1024.0}' "/proc/$pid/status" 2>/dev/null || echo 0)
  peak=$(awk '/^VmHWM:/ {printf "%.1f", $2/1024.0}' "/proc/$pid/status" 2>/dev/null || echo 0)
  pss=$(awk '/^Pss:/ {printf "%.1f", $2/1024.0}' "/proc/$pid/smaps_rollup" 2>/dev/null || echo 0)
  read -r gpu_u vram <<< "$(nvidia-smi --query-gpu=utilization.gpu,memory.used --format=csv,noheader,nounits 2>/dev/null | tr -d ',' || echo "-1 -1")"
  pvram=$(nvidia-smi --query-compute-apps=pid,used_memory --format=csv,noheader,nounits 2>/dev/null | awk -F', ' -v p="$pid" '$1==p{print $2}' | head -n 1 || true)
  [[ -z "$pvram" ]] && pvram="N/A"

  local actual_vp="1280x720"
  if [[ -n "$wid" ]]; then
    local wg wh
    wg=$(xwininfo -id "$wid" 2>/dev/null | awk '/Width:/ {w=$2} /Height:/ {h=$2} END{if(w&&h) print w"x"h}' || true)
    [[ -n "$wg" ]] && actual_vp="$wg"
  fi
  if [[ "$app" == "bamboviz" && -f "$logf" ]]; then
    local bvp; bvp=$(grep -oE 'Viewport: [0-9]+x[0-9]+' "$logf" | head -n 1 | awk '{print $2}' || true)
    [[ -n "$bvp" ]] && actual_vp="$bvp"
  fi

  local cpu_pct pub_cpu
  cpu_pct=$(python3 -c "print(f'{(($c2-$c1)/$clk)/$DUR*100.0:.2f}')")
  pub_cpu=$(python3 -c "print(f'{(($pc2-$pc1)/$clk)/$DUR*100.0:.2f}')")

  kill -TERM "$pid" 2>/dev/null || true
  sleep 0.4
  kill -9 "$pid" 2>/dev/null || true
  wait "$pid" 2>/dev/null || true
  sleep 0.8

  local b_fps="N/A" b_rx="N/A" b_uniq="N/A" b_skip="N/A"
  if [[ "$app" == "bamboviz" && -f "$bstats" ]]; then
    read -r b_fps b_rx b_uniq b_skip <<< "$(python3 - "$bstats" << 'PY'
import csv, sys
rows = list(csv.DictReader(open(sys.argv[1])))
if len(rows) >= 2:
    r0, r1 = rows[0], rows[-1]
    dt = max(1e-6, float(r1["elapsed_s"]) - float(r0["elapsed_s"]))
    df = int(r1["rendered_frames"]) - int(r0["rendered_frames"])
    print(f"{df/dt:.2f} {int(r1['rx_count'])-int(r0['rx_count'])} {int(r1['unique_ros_rendered'])-int(r0['unique_ros_rendered'])} {r1['busy_skips']}")
elif rows:
    r = rows[-1]
    print(f"{float(r['fps']):.2f} {r['rx_count']} {r['unique_ros_rendered']} {r['busy_skips']}")
else:
    print("N/A N/A N/A N/A")
PY
)"
  fi

  echo "$app,$scen,$rhz,$run,$startup_ms,$actual_vp,$cpu_pct,$rss,$pss,$peak,$pub_cpu,$gpu_u,$vram,$pvram,$b_fps,$b_rx,$b_uniq,$b_skip" >> "$OUT_CSV"
  echo "[fair] $app $scen ${rhz}Hz r$run: vp=$actual_vp cpu=${cpu_pct}% rss=${rss}MiB pss=${pss}MiB fps=$b_fps uniq=$b_uniq start=${startup_ms}ms"
}

run_scenario() {
  local scen="$1"; local topic="$2"; local pts="$3"; local rate="$4"; local rhz="$5"; local mode="$6"; local dur_label="$7"
  local cfg="$OUT_RV/fair_${scen}_${rhz}hz.rviz"
  make_rviz_cfg "$cfg" "$topic" "$rhz" "$dur_label"
  local pub_log="$OUT_LOG/fair_pub_${scen}_${rhz}hz.log"
  local ppid=""
  local total_pub_dur=$(( (WARMUP + DUR + 6) * 2 * REPEATS + 20 ))
  if [[ "$mode" == "static_once" ]]; then
    "$ROOT/build/bamboviz_test_publisher" --topic "$topic" --points "$pts" --once --static-tf --duration "$total_pub_dur" >"$pub_log" 2>&1 &
    ppid=$!
    sleep 1
  elif [[ "$mode" == "kitti07" ]]; then
    "$ROOT/build/bamboviz_kitti_publisher" --kitti-root "$KITTI_ROOT" --sequence 07 --topic "$topic" --speed 1.0 --loop --duration "$total_pub_dur" >"$pub_log" 2>&1 &
    ppid=$!
    sleep 1
  elif [[ "$mode" == "dynamic" ]]; then
    "$ROOT/build/bamboviz_test_publisher" --topic "$topic" --points "$pts" --rate "$rate" --mode preallocated --reliable --static-tf --duration "$total_pub_dur" >"$pub_log" 2>&1 &
    ppid=$!
    sleep 1
  fi

  local b_qos="reliable"
  [[ "$dur_label" == "Transient Local" ]] && b_qos="transient"

  for r in $(seq 1 "$REPEATS"); do
    local bs="/tmp/fair_bstats_${scen}_${rhz}_r${r}.csv"
    rm -f "$bs"
    if (( r % 2 == 1 )); then
      measure_one bamboviz "$scen" "$rhz" "$r" "$ppid" "$bs" \
        "$ROOT/build/bamboviz_app" --ros-topic "$topic" --fixed-frame map --qos "$b_qos" \
        --width 1280 --height 720 --collapse-sidebar --render-hz "$rhz" \
        --stats-log "$bs" --stats-interval 1.0 --grid 1 --axes 0
      measure_one rviz2 "$scen" "$rhz" "$r" "$ppid" "" rviz2 -d "$cfg"
    else
      measure_one rviz2 "$scen" "$rhz" "$r" "$ppid" "" rviz2 -d "$cfg"
      measure_one bamboviz "$scen" "$rhz" "$r" "$ppid" "$bs" \
        "$ROOT/build/bamboviz_app" --ros-topic "$topic" --fixed-frame map --qos "$b_qos" \
        --width 1280 --height 720 --collapse-sidebar --render-hz "$rhz" \
        --stats-log "$bs" --stats-interval 1.0 --grid 1 --axes 0
    fi
  done

  if [[ -n "$ppid" ]]; then
    kill -TERM "$ppid" 2>/dev/null || true
    wait "$ppid" 2>/dev/null || true
  fi
  echo "[qos_check $scen ${rhz}Hz] incompatible=$(grep -c 'incompatible QoS' "$pub_log" 2>/dev/null || true)"
}

# Benchmark A (True Static — 1 single latched message, 0 publishes during measurement)
run_scenario "Static_1M_Once" "/fair_static" 1000000 0 60 "static_once" "Transient Local"

# Benchmark B (Dynamic at matched 60 Hz render rate)
run_scenario "Dyn_100K_10Hz" "/fair_dyn" 100000 10 60 "dynamic" "Volatile"
run_scenario "Dyn_1M_10Hz"   "/fair_dyn" 1000000 10 60 "dynamic" "Volatile"
run_scenario "Dyn_1M_30Hz"   "/fair_dyn" 1000000 30 60 "dynamic" "Volatile"
run_scenario "KITTI_64ch_07" "/fair_kitti" 0 10 60 "kitti07" "Volatile"

# Render-rate sweep on 1M@10Hz (30 Hz & 120 Hz)
run_scenario "Dyn_1M_10Hz"   "/fair_dyn" 1000000 10 30 "dynamic" "Volatile"
run_scenario "Dyn_1M_10Hz"   "/fair_dyn" 1000000 10 120 "dynamic" "Volatile"

echo ""
echo "=== Task F3: External Visual Freshness Check (Visual Beacon, 1M@10Hz) ==="
FRESH_CSV="$OUT_RV/visual_freshness.csv"
echo "app,rate_hz,captures,unique_visual_hashes,duration_s,observed_hz" > "$FRESH_CSV"
for app in bamboviz rviz2; do
  cfg="$OUT_RV/fair_beacon.rviz"
  make_rviz_cfg "$cfg" "/fair_beacon" 60 "Volatile"
  "$ROOT/build/bamboviz_test_publisher" --topic /fair_beacon --points 100000 --rate 10 \
    --mode preallocated --reliable --static-tf --visual-beacon --duration 15 >/tmp/beacon_pub.log 2>&1 &
  ppid=$!
  sleep 0.8
  local_pat="bamboviz"; [[ "$app" == "rviz2" ]] && local_pat="rviz"
  existing=" $(xwininfo -root -tree 2>/dev/null | { grep -i "$local_pat" || true; } | awk '{print $1}' | tr '\n' ' ') "
  if [[ "$app" == "bamboviz" ]]; then
    "$ROOT/build/bamboviz_app" --ros-topic /fair_beacon --fixed-frame map --qos reliable \
      --width 1280 --height 720 --collapse-sidebar --render-hz 60 --color-mode intensity >/dev/null 2>&1 &
  else
    rviz2 -d "$cfg" >/dev/null 2>&1 &
  fi
  apid=$!
  wid=""
  for _ in $(seq 1 100); do
    new_ids=$(xwininfo -root -tree 2>/dev/null | { grep -i "$local_pat" || true; } | awk '{print $1}' || true)
    for cand in $new_ids; do
      if [[ "$existing" != *" $cand "* ]]; then
        if xwininfo -id "$cand" 2>/dev/null | grep -q "Map State: IsViewable"; then wid="$cand"; break; fi
      fi
    done
    [[ -n "$wid" ]] && break
    sleep 0.05
  done
  sleep 2
  rm -rf /tmp/fresh_${app} && mkdir -p /tmp/fresh_${app}
  t0=$(date +%s.%N)
  n=0
  if [[ -n "$wid" ]]; then
    for i in $(seq 1 40); do
      import -window "$wid" "/tmp/fresh_${app}/f_${i}.png" 2>/dev/null || true
      n=$((n + 1))
      sleep 0.1
    done
  fi
  t1=$(date +%s.%N)
  uniq_h=$(md5sum /tmp/fresh_${app}/*.png 2>/dev/null | awk '{print $1}' | sort -u | wc -l || echo 0)
  dt=$(python3 -c "print(f'{$t1-$t0:.2f}')")
  ohz=$(python3 -c "print(f'{$uniq_h/max(0.1, $t1-$t0):.2f}')")
  echo "$app,10,$n,$uniq_h,$dt,$ohz" >> "$FRESH_CSV"
  echo "[freshness] $app: captures=$n unique_frames=$uniq_h over ${dt}s (${ohz} Hz)"
  kill -TERM "$apid" "$ppid" 2>/dev/null || true
  sleep 0.4
  kill -9 "$apid" "$ppid" 2>/dev/null || true
  wait "$apid" "$ppid" 2>/dev/null || true
  rm -rf /tmp/fresh_${app}
done

echo "=== FAIR RVIZ2 COMPARISON DONE ==="

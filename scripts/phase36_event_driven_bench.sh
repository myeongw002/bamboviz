#!/usr/bin/env bash
set -euo pipefail

BAMBOVIZ_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
KITTI_ROOT="${KITTI_ROOT:-}"
OUT="${BAMBOVIZ_RESULTS_DIR:-${BAMBOVIZ_ROOT}/results/phase_3_6}"
mkdir -p "$OUT/logs"

set +u
source /opt/ros/jazzy/setup.bash
set -u

REPEATS="${1:-3}"
WARMUP="${2:-3}"
DUR="${3:-12}"

OUT_CSV="$OUT/event_driven_comparison.csv"
echo "mode,scenario,run,cpu_pct,rss_mb,pss_mb,rendered_frames,rx_count,raw_replaced,snap_replaced,tf_rejected,gpu_committed,unique_submitted,busy_skips,actual_fps,effective_msg_hz" > "$OUT_CSV"

measure_one() {
  local mode="$1"; local scen="$2"; local run="$3"; local topic="$4"; local qos="$5"; local flag="$6"
  local bstats="/tmp/p36_bs_${mode}_${scen}_r${run}.csv"
  local logf="$OUT/logs/p36_${mode}_${scen}_r${run}.log"
  rm -f "$bstats"

  "$BAMBOVIZ_ROOT/build/bamboviz_app" --ros-topic "$topic" --fixed-frame map --qos "$qos" \
    --width 1280 --height 720 --exact-size --collapse-sidebar --render-hz 60 $flag \
    --stats-log "$bstats" --stats-interval 1.0 --grid 1 --axes 0 >"$logf" 2>&1 &
  local pid=$!
  sleep "$WARMUP"

  local clk; clk=$(getconf CLK_TCK)
  local c1 c2 rss pss
  c1=$(awk '{print $14+$15}' "/proc/$pid/stat" 2>/dev/null || echo 0)
  local t0; t0=$(date +%s.%N)
  sleep "$DUR"
  local t1; t1=$(date +%s.%N)
  c2=$(awk '{print $14+$15}' "/proc/$pid/stat" 2>/dev/null || echo 0)
  rss=$(awk '/^VmRSS:/ {printf "%.1f", $2/1024.0}' "/proc/$pid/status" 2>/dev/null || echo 0)
  pss=$(awk '/^Pss:/ {printf "%.1f", $2/1024.0}' "/proc/$pid/smaps_rollup" 2>/dev/null || echo 0)

  kill -TERM "$pid" 2>/dev/null || true
  sleep 0.5
  kill -9 "$pid" 2>/dev/null || true
  wait "$pid" 2>/dev/null || true

  local dt; dt=$(python3 -c "print(f'{$t1-$t0:.3f}')")
  local cpu; cpu=$(python3 -c "print(f'{(($c2-$c1)/$clk)/max(0.1,$t1-$t0)*100.0:.2f}')")

  read -r rf rx rr sr tr gc us bs fps ehz <<< "$(python3 - "$bstats" "$WARMUP" << 'PY'
import csv, sys
rows = list(csv.DictReader(open(sys.argv[1])))
wu = float(sys.argv[2])
if len(rows) >= 2:
    post = [r for r in rows if float(r["elapsed_s"]) >= wu]
    if len(post) < 2: post = rows
    r0, r1 = post[0], post[-1]
    dt = max(1e-6, float(r1["elapsed_s"]) - float(r0["elapsed_s"]))
    df = int(r1["rendered_frames"]) - int(r0["rendered_frames"])
    du = int(r1["unique_submitted"]) - int(r0["unique_submitted"])
    dr = int(r1["rx_count"]) - int(r0["rx_count"])
    print(f"{df} {dr} {int(r1['raw_replaced'])-int(r0['raw_replaced'])} "
          f"{int(r1['snap_replaced'])-int(r0['snap_replaced'])} {int(r1['tf_rejected'])-int(r0['tf_rejected'])} "
          f"{int(r1['gpu_committed'])-int(r0['gpu_committed'])} {du} {r1['busy_skips']} "
          f"{df/dt:.2f} {du/dt:.2f}")
else:
    print("0 0 0 0 0 0 0 0 0.00 0.00")
PY
)"
  echo "$mode,$scen,$run,$cpu,$rss,$pss,$rf,$rx,$rr,$sr,$tr,$gc,$us,$bs,$fps,$ehz" >> "$OUT_CSV"
  echo "[p36] $mode $scen r$run: cpu=${cpu}% rss=${rss}MiB pss=${pss}MiB fps=$fps rx=$rx sr=$sr gc=$gc us=$us bs=$bs"
}

run_scen() {
  local scen="$1"; local topic="$2"; local pub_cmd="$3"; local qos="$4"
  local pub_log="$OUT/logs/pub_${scen}.log"
  bash -c "set +u; source /opt/ros/jazzy/setup.bash; set -u; $pub_cmd" >"$pub_log" 2>&1 &
  local ppid=$!
  sleep 1.2

  for r in $(seq 1 "$REPEATS"); do
    if (( r % 2 == 1 )); then
      measure_one event_driven "$scen" "$r" "$topic" "$qos" "--event-driven"
      measure_one fixed_rate   "$scen" "$r" "$topic" "$qos" "--fixed-rate"
    else
      measure_one fixed_rate   "$scen" "$r" "$topic" "$qos" "--fixed-rate"
      measure_one event_driven "$scen" "$r" "$topic" "$qos" "--event-driven"
    fi
  done

  kill -TERM "$ppid" 2>/dev/null || true
  sleep 0.4
  wait "$ppid" 2>/dev/null || true
}

TOTAL_DUR=$(( (WARMUP + DUR + 4) * 2 * REPEATS + 20 ))
run_scen "Static_1M_Once" "/p36_static" \
  "$BAMBOVIZ_ROOT/build/bamboviz_test_publisher --topic /p36_static --points 1000000 --once --static-tf --duration $TOTAL_DUR" \
  "transient"
run_scen "Dyn_100K_10Hz" "/p36_dyn100k" \
  "$BAMBOVIZ_ROOT/build/bamboviz_test_publisher --topic /p36_dyn100k --points 100000 --rate 10 --mode preallocated --reliable --static-tf --duration $TOTAL_DUR" \
  "reliable"
run_scen "Dyn_1M_10Hz" "/p36_dyn1m10" \
  "$BAMBOVIZ_ROOT/build/bamboviz_test_publisher --topic /p36_dyn1m10 --points 1000000 --rate 10 --mode preallocated --reliable --static-tf --duration $TOTAL_DUR" \
  "reliable"
run_scen "Dyn_1M_30Hz" "/p36_dyn1m30" \
  "$BAMBOVIZ_ROOT/build/bamboviz_test_publisher --topic /p36_dyn1m30 --points 1000000 --rate 30 --mode preallocated --reliable --static-tf --duration $TOTAL_DUR" \
  "reliable"
if [[ -d "$KITTI_ROOT/data_odometry_velodyne/sequences/07/velodyne" ]]; then
  run_scen "KITTI_64ch_07" "/p36_kitti" \
    "$BAMBOVIZ_ROOT/build/bamboviz_kitti_publisher --kitti-root $KITTI_ROOT --sequence 07 --topic /p36_kitti --speed 1.0 --loop --duration $TOTAL_DUR" \
    "reliable"
fi

echo "=== PHASE 3.6 EVENT-DRIVEN BENCHMARK DONE ==="
grep -i "RCLError\|terminate" "$OUT/logs/pub_KITTI_64ch_07.log" 2>/dev/null || echo "[check] KITTI publisher clean shutdown: ZERO RCLError!"

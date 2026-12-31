#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
KITTI_ROOT="${KITTI_ROOT:-}"
OUT="${BAMBOVIZ_RESULTS_DIR:-$ROOT/results/phase_3_6/stability}"
mkdir -p "$OUT"

set +u
source /opt/ros/jazzy/setup.bash
set -u

DUR="${1:-1800}"   # Default: 30 minutes per soak scenario
INTERVAL="${2:-5}" # Sample every 5 seconds
ONLY="${3:-all}"   # Optional: idle | static_1m | dynamic_1m_10hz | kitti_seq07 | all

run_soak() {
  local name="$1"; local pub_cmd="$2"; local app_args="$3"
  local csv="$OUT/soak_${name}.csv"
  local bstats="/tmp/soak_bstats_${name}.csv"
  rm -f "$csv" "$bstats"
  echo "elapsed_s,rss_mb,pss_mb,private_dirty_mb,cpu_pct,threads,fds,sys_gpu_pct,sys_vram_mb,rendered_frames,gpu_committed,unique_submitted,active_gpu_buffers,pending_callbacks,rx_count,raw_replaced,snap_replaced,tf_rejected" > "$csv"

  local ppid=""
  if [[ -n "$pub_cmd" ]]; then
    bash -c "$pub_cmd" >"$OUT/pub_${name}.log" 2>&1 &
    ppid=$!
    sleep 1.5
  fi

  $ROOT/build/bamboviz_app $app_args --stats-log "$bstats" --stats-interval "$INTERVAL" --max-runtime "$((DUR + 5))" >"$OUT/app_${name}.log" 2>&1 &
  local pid=$!
  local clk; clk=$(getconf CLK_TCK)
  local prev_c=0
  local t0; t0=$(date +%s)

  while kill -0 "$pid" 2>/dev/null; do
    local now; now=$(date +%s)
    local el=$((now - t0))
    if (( el > DUR )); then break; fi
    local rss pss pdirty c thr fds gpu_u vram
    rss=$(awk '/^VmRSS:/ {printf "%.1f", $2/1024.0}' "/proc/$pid/status" 2>/dev/null || echo 0)
    pss=$(awk '/^Pss:/ {printf "%.1f", $2/1024.0}' "/proc/$pid/smaps_rollup" 2>/dev/null || echo 0)
    pdirty=$(awk '/^Private_Dirty:/ {printf "%.1f", $2/1024.0}' "/proc/$pid/smaps_rollup" 2>/dev/null || echo 0)
    c=$(awk '{print $14+$15}' "/proc/$pid/stat" 2>/dev/null || echo 0)
    thr=$(awk '/^Threads:/ {print $2}' "/proc/$pid/status" 2>/dev/null || echo 0)
    fds=$(ls "/proc/$pid/fd" 2>/dev/null | wc -l || echo 0)
    read -r gpu_u vram <<< "$(nvidia-smi --query-gpu=utilization.gpu,memory.used --format=csv,noheader,nounits 2>/dev/null | tr -d ',' || echo "-1 -1")"

    local cpu="0.00"
    if (( prev_c > 0 )); then
      cpu=$(python3 -c "print(f'{(($c-$prev_c)/$clk)/$INTERVAL*100.0:.2f}')")
    fi
    prev_c=$c

    local rf=0 gc=0 us=0 ab=0 pc=0 rx=0 rr=0 sr=0 tr=0
    if [[ -f "$bstats" ]]; then
      local last; last=$(tail -n 1 "$bstats" 2>/dev/null || true)
      if [[ -n "$last" && "$last" != elapsed_s* ]]; then
        IFS=',' read -r _ rf gc us _ _ _ _ _ ab pc _ _ _ _ _ _ _ _ rx rr _ _ _ _ tr sr _ _ <<< "$last"
      fi
    fi
    echo "$el,$rss,$pss,$pdirty,$cpu,$thr,$fds,$gpu_u,$vram,$rf,$gc,$us,$ab,$pc,$rx,$rr,$sr,$tr" >> "$csv"
    sleep "$INTERVAL"
  done

  kill -TERM "$pid" 2>/dev/null || true
  sleep 0.5
  kill -9 "$pid" 2>/dev/null || true
  wait "$pid" 2>/dev/null || true
  if [[ -n "$ppid" ]]; then
    kill -TERM "$ppid" 2>/dev/null || true
    wait "$ppid" 2>/dev/null || true
  fi
  echo "[soak] Completed $name (${DUR}s) -> $csv"
}

echo "=== Starting Phase 3.6 Soak Suite (duration=${DUR}s, interval=${INTERVAL}s, only=${ONLY}) ==="
if [[ "$ONLY" == "all" || "$ONLY" == "idle" ]]; then
  run_soak "idle" "" "--points 0 --width 1280 --height 720 --exact-size --collapse-sidebar"
fi
if [[ "$ONLY" == "all" || "$ONLY" == "static_1m" ]]; then
  run_soak "static_1m" "" "--points 1000000 --width 1280 --height 720 --exact-size --collapse-sidebar"
fi
if [[ "$ONLY" == "all" || "$ONLY" == "dynamic_1m_10hz" ]]; then
  run_soak "dynamic_1m_10hz" \
    "source /opt/ros/jazzy/setup.bash && $ROOT/build/bamboviz_test_publisher --topic /soak_dyn --points 1000000 --rate 10 --mode preallocated --reliable --static-tf --duration $((DUR + 15))" \
    "--ros-topic /soak_dyn --fixed-frame map --qos reliable --width 1280 --height 720 --exact-size --collapse-sidebar --render-hz 60"
fi
if [[ "$ONLY" == "all" || "$ONLY" == "kitti_seq07" ]]; then
  if [[ -n "$KITTI_ROOT" && -d "$KITTI_ROOT/data_odometry_velodyne/sequences/07/velodyne" ]]; then
    run_soak "kitti_seq07" \
      "source /opt/ros/jazzy/setup.bash && $ROOT/build/bamboviz_kitti_publisher --kitti-root $KITTI_ROOT --sequence 07 --topic /soak_kitti --speed 1.0 --loop --duration $((DUR + 15))" \
      "--ros-topic /soak_kitti --fixed-frame map --qos reliable --width 1280 --height 720 --exact-size --collapse-sidebar --render-hz 60"
  else
    echo "[soak] Skipping kitti_seq07 (set KITTI_ROOT to enable)"
  fi
fi
echo "=== SOAK SUITE COMPLETE ==="

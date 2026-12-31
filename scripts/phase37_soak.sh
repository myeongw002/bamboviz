#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
KITTI_ROOT="${KITTI_ROOT:-/media/myungw00/256GB_SSD/kitti}"
OUT="${BAMBOVIZ_RESULTS_DIR:-$ROOT/results/phase_3_7/stability}"
PROG="$ROOT/results/phase_3_7/progress.json"
mkdir -p "$OUT"

set +u
source /opt/ros/jazzy/setup.bash
set -u

DUR="${1:-1800}"    # Mandatory default: 1,800 s (30 min) per scenario
WARMUP="${2:-10}"   # Excluded from measurement duration
INTERVAL="${3:-10}" # Sample every 10 s
ONLY="${4:-all}"    # idle | static_1m | dynamic_1m_10hz | kitti_seq07 | all

update_progress() {
  local stage="$1" status="$2" note="$3"
  python3 - "$PROG" "$stage" "$status" "$note" << 'PY'
import json, sys, time
from pathlib import Path
p = Path(sys.argv[1])
p.parent.mkdir(parents=True, exist_ok=True)
data = json.loads(p.read_text()) if p.exists() else {}
data.setdefault("soak", {})[sys.argv[2]] = {
    "status": sys.argv[3],
    "note": sys.argv[4],
    "updated_at": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
}
data["current_phase"] = f"soak:{sys.argv[2]}"
data["updated_at"] = time.strftime("%Y-%m-%dT%H:%M:%S%z")
p.write_text(json.dumps(data, indent=2))
PY
}

run_soak() {
  local name="$1"; local pub_cmd="$2"; local app_args="$3"; local expect_rx="$4"
  local csv="$OUT/soak_${name}.csv"
  local meta="$OUT/meta_${name}.json"
  local bstats="$OUT/bstats_${name}.csv"
  local latcsv="$OUT/latency_${name}.csv"
  local ready="$OUT/${name}.ready"
  local app_log="$OUT/app_${name}.log"
  local pub_log="$OUT/pub_${name}.log"
  rm -f "$csv" "$meta" "$bstats" "$latcsv" "$ready" "$app_log" "$pub_log"

  echo "elapsed_s,wall_iso,app_alive,pub_alive,rss_mb,pss_mb,private_dirty_mb,cpu_pct,threads,fds,sys_gpu_pct,sys_vram_mb,proc_vram_mb,rendered_frames,gpu_committed,unique_encoded,unique_submitted,gpu_completed,busy_skips,alloc_failures,active_gpu_buffers,pending_callbacks,validation_errors,points,rx_count,raw_replaced,snap_replaced,tf_rejected,tf_stale" > "$csv"

  update_progress "$name" "STARTING" "target=${DUR}s warmup=${WARMUP}s interval=${INTERVAL}s"

  local ppid=""
  if [[ -n "$pub_cmd" ]]; then
    bash -c "$pub_cmd" >"$pub_log" 2>&1 &
    ppid=$!
    sleep 1.5
  fi

  local total_max=$((DUR + WARMUP + 90))
  "$ROOT/build/bamboviz_app" $app_args \
    --stats-log "$bstats" --stats-interval "$INTERVAL" \
    --latency-log "$latcsv" --ready-file "$ready" \
    --max-runtime "$total_max" >"$app_log" 2>&1 &
  local pid=$!

  # Wait up to 30 s for ready file
  local ready_ok=0
  for _ in $(seq 1 600); do
    if ! kill -0 "$pid" 2>/dev/null; then break; fi
    if [[ -f "$ready" ]] && grep -q "status=READY" "$ready"; then
      ready_ok=1
      break
    fi
    sleep 0.05
  done
  if (( ready_ok == 0 )); then
    echo "[soak FAIL] $name never reached READY"
    update_progress "$name" "INVALID_SETUP" "ready timeout"
    kill -TERM "$pid" 2>/dev/null || true
    [[ -n "$ppid" ]] && kill -TERM "$ppid" 2>/dev/null || true
    return 1
  fi

  echo "[soak] $name READY. Warming up ${WARMUP}s..."
  sleep "$WARMUP"

  local clk; clk=$(getconf CLK_TCK)
  local prev_c prev_t
  prev_c=$(awk '{print $14+$15}' "/proc/$pid/stat" 2>/dev/null || echo 0)
  prev_t=$(python3 -c "import time; print(f'{time.monotonic():.6f}')")
  local t0; t0=$(python3 -c "import time; print(f'{time.monotonic():.6f}')")
  local wall_start; wall_start=$(date -Iseconds)
  local samples=0
  local crashed=0
  local pub_dead=0

  update_progress "$name" "RUNNING" "started=${wall_start} target=${DUR}s"

  while true; do
    sleep "$INTERVAL"
    local now; now=$(python3 -c "import time; print(f'{time.monotonic():.6f}')")
    local el; el=$(python3 -c "print(f'{$now - $t0:.2f}')")
    local dt; dt=$(python3 -c "print(f'{max(0.001, $now - $prev_t):.6f}')")

    local app_alive=0; kill -0 "$pid" 2>/dev/null && app_alive=1
    local p_alive="N/A"
    if [[ -n "$ppid" ]]; then
      p_alive=0; kill -0 "$ppid" 2>/dev/null && p_alive=1
      (( p_alive == 0 )) && pub_dead=1
    fi

    if (( app_alive == 0 )); then
      crashed=1
      echo "$(python3 -c "print(f'{$el}')"),$(date -Iseconds),0,$p_alive,0,0,0,0,0,0,-1,-1,N/A,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0" >> "$csv"
      break
    fi

    local rss pss pdirty c thr fds gpu_u vram pvram
    rss=$(awk '/^VmRSS:/ {printf "%.1f", $2/1024.0}' "/proc/$pid/status" 2>/dev/null || echo 0)
    pss=$(awk '/^Pss:/ {printf "%.1f", $2/1024.0}' "/proc/$pid/smaps_rollup" 2>/dev/null || echo 0)
    pdirty=$(awk '/^Private_Dirty:/ {printf "%.1f", $2/1024.0}' "/proc/$pid/smaps_rollup" 2>/dev/null || echo 0)
    c=$(awk '{print $14+$15}' "/proc/$pid/stat" 2>/dev/null || echo 0)
    thr=$(awk '/^Threads:/ {print $2}' "/proc/$pid/status" 2>/dev/null || echo 0)
    fds=$(ls "/proc/$pid/fd" 2>/dev/null | wc -l || echo 0)
    read -r gpu_u vram <<< "$(nvidia-smi --query-gpu=utilization.gpu,memory.used --format=csv,noheader,nounits 2>/dev/null | tr -d ',' || echo "-1 -1")"
    pvram=$(nvidia-smi --query-compute-apps=pid,used_memory --format=csv,noheader,nounits 2>/dev/null | awk -F', ' -v p="$pid" '$1==p{print $2}' | head -n 1 || true)
    [[ -z "$pvram" ]] && pvram="N/A"

    local cpu; cpu=$(python3 -c "print(f'{(($c-$prev_c)/$clk)/$dt*100.0:.2f}')")
    prev_c=$c
    prev_t=$now

    # Parse last stats CSV row safely using Python DictReader
    read -r rf gc ue us gd bs af ab pc ve pts rx rr sr tr tfs <<< "$(python3 - "$bstats" << 'PY'
import csv, sys
from pathlib import Path
p = Path(sys.argv[1])
if not p.exists():
    print("0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0")
    raise SystemExit
try:
    with open(p, newline="") as f:
        rows = list(csv.DictReader(f))
    if not rows:
        print("0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0")
    else:
        r = rows[-1]
        print(
            r.get("rendered_frames",0), r.get("gpu_committed",0),
            r.get("unique_encoded",0), r.get("unique_submitted",0),
            r.get("gpu_completed",0), r.get("busy_skips",0),
            r.get("alloc_failures",0), r.get("active_gpu_buffers",0),
            r.get("pending_callbacks",0), r.get("validation_errors",0),
            r.get("points",0), r.get("rx_count",0),
            r.get("raw_replaced",0), r.get("snap_replaced",0),
            r.get("tf_rejected",0), r.get("tf_stale",0),
        )
except Exception:
    print("0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0")
PY
)"
    echo "$el,$(date -Iseconds),$app_alive,$p_alive,$rss,$pss,$pdirty,$cpu,$thr,$fds,$gpu_u,$vram,$pvram,$rf,$gc,$ue,$us,$gd,$bs,$af,$ab,$pc,$ve,$pts,$rx,$rr,$sr,$tr,$tfs" >> "$csv"
    samples=$((samples + 1))

    if (( samples % 6 == 0 )); then
      update_progress "$name" "RUNNING" "elapsed=${el}s/${DUR}s rss=${rss}MiB cpu=${cpu}% rx=${rx} sub=${us}"
      echo "[soak $name] ${el}s/${DUR}s | rss=${rss}MiB pss=${pss}MiB cpu=${cpu}% thr=${thr} fds=${fds} rx=${rx} sub=${us} err=${ve}"
    fi

    local done_flag; done_flag=$(python3 -c "print(1 if $el >= $DUR else 0)")
    if (( done_flag == 1 )); then break; fi
  done

  local wall_end; wall_end=$(date -Iseconds)
  local final_el; final_el=$(python3 -c "import time; print(f'{time.monotonic() - $t0:.2f}')")

  kill -TERM "$pid" 2>/dev/null || true
  sleep 0.5
  kill -9 "$pid" 2>/dev/null || true
  wait "$pid" 2>/dev/null || true
  if [[ -n "$ppid" ]]; then
    kill -TERM "$ppid" 2>/dev/null || true
    sleep 0.3
    kill -9 "$ppid" 2>/dev/null || true
    wait "$ppid" 2>/dev/null || true
  fi

  # Evaluate soak pass/fail metadata cleanly
  python3 - "$meta" "$name" "$DUR" "$final_el" "$WARMUP" "$INTERVAL" "$wall_start" "$wall_end" "$samples" "$crashed" "$pub_dead" "$expect_rx" "$csv" << 'PY'
import csv, json, sys
from pathlib import Path

meta_p, name, target_s, actual_s, warmup_s, interval_s, w0, w1, samples, crashed, pub_dead, expect_rx, csv_p = sys.argv[1:]
rows = list(csv.DictReader(open(csv_p)))
first = rows[0] if rows else {}
last = rows[-1] if rows else {}
rss_vals = [float(r["rss_mb"]) for r in rows if float(r["rss_mb"]) > 0]
pss_vals = [float(r["pss_mb"]) for r in rows if float(r["pss_mb"]) > 0]
cpu_vals = [float(r["cpu_pct"]) for r in rows if r["app_alive"] == "1"]
verr = int(last.get("validation_errors", 0)) if last else 0
rx_delta = (int(last.get("rx_count", 0)) - int(first.get("rx_count", 0))) if (first and last) else 0
sub_delta = (int(last.get("unique_submitted", 0)) - int(first.get("unique_submitted", 0))) if (first and last) else 0
rss_slope_per_min = 0.0
if len(rss_vals) >= 2 and float(actual_s) > 0:
    rss_slope_per_min = (rss_vals[-1] - rss_vals[0]) / (float(actual_s) / 60.0)
ok = (
    int(crashed) == 0
    and int(pub_dead) == 0
    and float(actual_s) >= float(target_s) - 1.0
    and verr == 0
    and (int(expect_rx) == 0 or rx_delta > 0)
)
m = {
    "scenario": name,
    "status": "PASS" if ok else "FAIL",
    "target_duration_s": float(target_s),
    "actual_duration_s": float(actual_s),
    "warmup_s": float(warmup_s),
    "interval_s": float(interval_s),
    "wall_start": w0,
    "wall_end": w1,
    "samples": int(samples),
    "crashed": bool(int(crashed)),
    "pub_died_early": bool(int(pub_dead)),
    "validation_errors": verr,
    "rx_delta": rx_delta,
    "unique_submitted_delta": sub_delta,
    "rss_start_mb": rss_vals[0] if rss_vals else 0.0,
    "rss_end_mb": rss_vals[-1] if rss_vals else 0.0,
    "rss_min_mb": min(rss_vals) if rss_vals else 0.0,
    "rss_max_mb": max(rss_vals) if rss_vals else 0.0,
    "rss_slope_mb_per_min": round(rss_slope_per_min, 4),
    "pss_start_mb": pss_vals[0] if pss_vals else 0.0,
    "pss_end_mb": pss_vals[-1] if pss_vals else 0.0,
    "cpu_mean_pct": round(sum(cpu_vals) / len(cpu_vals), 2) if cpu_vals else 0.0,
    "cpu_max_pct": round(max(cpu_vals), 2) if cpu_vals else 0.0,
    "threads_start": int(first.get("threads", 0)) if first else 0,
    "threads_end": int(last.get("threads", 0)) if last else 0,
    "fds_start": int(first.get("fds", 0)) if first else 0,
    "fds_end": int(last.get("fds", 0)) if last else 0,
}
Path(meta_p).write_text(json.dumps(m, indent=2))
print(f"[soak DONE] {name}: {m['status']} | {m['actual_duration_s']}s | rss {m['rss_start_mb']}->{m['rss_end_mb']} MiB ({m['rss_slope_mb_per_min']:+.4f}/min) | cpu={m['cpu_mean_pct']}% | rx_d={rx_delta} sub_d={sub_delta}")
PY
  update_progress "$name" "DONE" "actual=${final_el}s"
}

echo "=== Phase 3.7 Soak Suite (duration=${DUR}s, warmup=${WARMUP}s, interval=${INTERVAL}s, only=${ONLY}) ==="
PUB_DUR=$((DUR + WARMUP + 120))
if [[ "$ONLY" == "all" || "$ONLY" == "idle" ]]; then
  run_soak "idle" "" "--points 0 --width 1280 --height 720 --exact-size --collapse-sidebar --event-driven" 0
fi
if [[ "$ONLY" == "all" || "$ONLY" == "static_1m" ]]; then
  run_soak "static_1m" "" "--points 1000000 --width 1280 --height 720 --exact-size --collapse-sidebar --event-driven" 0
fi
if [[ "$ONLY" == "all" || "$ONLY" == "dynamic_1m_10hz" ]]; then
  run_soak "dynamic_1m_10hz" \
    "source /opt/ros/jazzy/setup.bash && $ROOT/build/bamboviz_test_publisher --topic /p37_soak_dyn --points 1000000 --rate 10 --mode preallocated --reliable --static-tf --duration $PUB_DUR" \
    "--ros-topic /p37_soak_dyn --fixed-frame map --qos reliable --width 1280 --height 720 --exact-size --collapse-sidebar --event-driven --render-hz 60 --color-mode intensity" 1
fi
if [[ "$ONLY" == "all" || "$ONLY" == "kitti_seq07" ]]; then
  if [[ -n "$KITTI_ROOT" && -d "$KITTI_ROOT/data_odometry_velodyne/sequences/07/velodyne" ]]; then
    run_soak "kitti_seq07" \
      "source /opt/ros/jazzy/setup.bash && $ROOT/build/bamboviz_kitti_publisher --kitti-root $KITTI_ROOT --sequence 07 --topic /p37_soak_kitti --speed 1.0 --loop --duration $PUB_DUR" \
      "--ros-topic /p37_soak_kitti --fixed-frame map --qos reliable --width 1280 --height 720 --exact-size --collapse-sidebar --event-driven --render-hz 60 --color-mode intensity" 1
  else
    echo "[soak FAIL] KITTI_ROOT invalid: $KITTI_ROOT"
    exit 1
  fi
fi
echo "=== PHASE 3.7 SOAK COMPLETE ==="

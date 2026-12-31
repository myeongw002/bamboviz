#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT_PIPE="$ROOT/results/phase_3_5/pipeline"
OUT_DDS="$ROOT/results/phase_3_5/dds"
OUT_LOG="$ROOT/results/phase_3_5/logs"
mkdir -p "$OUT_PIPE" "$OUT_DDS" "$OUT_LOG"

set +u
source /opt/ros/jazzy/setup.bash
set -u

echo "=== [1] Publisher Mode Audit (No Subscriber vs Minimal Sub) ==="
PUB_AUDIT="$OUT_PIPE/publisher_audit.csv"
echo "mode,sub_type,points,target_hz,published,actual_hz,avg_pub_ms,max_pub_ms,deadline_miss,pub_cpu_pct,pub_rss_mb" > "$PUB_AUDIT"

run_pub_case() {
  local mode="$1"; local subtype="$2"; local pts="$3"; local hz="$4"; local dur="${5:-8}"
  local spid=""
  if [[ "$subtype" == "minimal_sub" ]]; then
    "$ROOT/build/bamboviz_ros2_bench" --topic /pub_audit --ablation c2 --qos best_effort \
      --warmup 1 --duration "$((dur + 1))" --wait-first-ms 0 --csv /tmp/tmp_c2.csv >/dev/null 2>&1 &
    spid=$!
    sleep 0.5
  fi
  local log="/tmp/pub_audit_${mode}_${subtype}_${pts}_${hz}.log"
  local clk; clk=$(getconf CLK_TCK)
  "$ROOT/build/bamboviz_test_publisher" --topic /pub_audit --points "$pts" --rate "$hz" \
    --mode "$mode" --duration "$dur" >"$log" 2>&1 &
  local ppid=$!
  sleep 1
  local c1 c2 rss
  c1=$(awk '{print $14+$15}' "/proc/$ppid/stat" 2>/dev/null || echo 0)
  sleep "$((dur - 2))"
  c2=$(awk '{print $14+$15}' "/proc/$ppid/stat" 2>/dev/null || echo 0)
  rss=$(awk '/^VmRSS:/ {printf "%.1f", $2/1024.0}' "/proc/$ppid/status" 2>/dev/null || echo 0)
  wait "$ppid" || true
  if [[ -n "$spid" ]]; then
    kill "$spid" 2>/dev/null || true
    wait "$spid" 2>/dev/null || true
  fi
  local cpu; cpu=$(python3 -c "print(f'{(($c2-$c1)/$clk)/($dur-2)*100.0:.2f}')")
  local done_line; done_line=$(grep '\[pub\] Done\.' "$log" | tail -n 1)
  local pub_n act_hz avg_ms max_ms miss
  pub_n=$(echo "$done_line" | sed -E 's/.*published=([0-9]+).*/\1/')
  act_hz=$(echo "$done_line" | sed -E 's/.*actual_hz=([0-9.]+).*/\1/')
  avg_ms=$(echo "$done_line" | sed -E 's/.*avg_pub_ms=([0-9.]+).*/\1/')
  max_ms=$(echo "$done_line" | sed -E 's/.*max_pub_ms=([0-9.]+).*/\1/')
  miss=$(echo "$done_line" | sed -E 's/.*deadline_miss=([0-9]+).*/\1/')
  echo "$mode,$subtype,$pts,$hz,$pub_n,$act_hz,$avg_ms,$max_ms,$miss,$cpu,$rss" >> "$PUB_AUDIT"
  echo "[pub_audit] $mode/$subtype ${pts}@${hz}Hz -> act=${act_hz}Hz avg_pub=${avg_ms}ms miss=${miss} cpu=${cpu}%"
}

for m in legacy preallocated mutated; do
  run_pub_case "$m" "no_sub" 1000000 10 6
  run_pub_case "$m" "no_sub" 1000000 30 6
  run_pub_case "$m" "minimal_sub" 1000000 30 6
done

echo ""
echo "=== [2] Stage-by-Stage Ablation C0..C6 (Preallocated Pub, Reliable) ==="
ABL_CSV="$OUT_PIPE/ablation_c0_c6.csv"
rm -f "$ABL_CSV"
for hz in 10 30; do
  echo "--- C0 Publisher Only 1M@${hz}Hz ---"
  "$ROOT/build/bamboviz_test_publisher" --topic /ablation_pts --points 1000000 --rate "$hz" \
    --mode preallocated --reliable --duration 8 >"$OUT_LOG/ablation_c0_${hz}.log" 2>&1
  grep '\[pub\] Done\.' "$OUT_LOG/ablation_c0_${hz}.log"

  for ab in c2 c3 c4 c5 c6; do
    "$ROOT/build/bamboviz_test_publisher" --topic /ablation_pts --points 1000000 --rate "$hz" \
      --mode preallocated --reliable --duration 14 >"$OUT_LOG/pub_ab_${ab}_${hz}.log" 2>&1 &
    ppid=$!
    sleep 1
    "$ROOT/build/bamboviz_ros2_bench" --topic /ablation_pts --ablation "$ab" --strategy sync2 \
      --qos reliable --scenario "Ablation_1M_${hz}Hz" --warmup 2 --duration 8 --csv "$ABL_CSV" \
      | tee -a "$OUT_LOG/ablation_bench.log"
    kill "$ppid" 2>/dev/null || true
    wait "$ppid" 2>/dev/null || true
    sleep 0.5
  done
done

echo ""
echo "=== [3] DDS & QoS Matrix (rmw_fastrtps_cpp, 1M@10Hz & 1M@30Hz) ==="
DDS_CSV="$OUT_DDS/dds_qos_matrix.csv"
rm -f "$DDS_CSV"

# Create temporary process-scoped UDP-only FastDDS XML (never modifies global DDS config)
UDP_XML="/tmp/bamboviz_fastdds_udp_only.xml"
cat > "$UDP_XML" << 'EOF'
<?xml version="1.0" encoding="UTF-8" ?>
<profiles xmlns="http://www.eprosima.com/XMLSchemas/fastRTPS_Profiles">
    <transport_descriptors>
        <transport_descriptor>
            <transport_id>udp_only</transport_id>
            <type>UDPv4</type>
        </transport_descriptor>
    </transport_descriptors>
    <participant profile_name="participant_udp_only" is_default_profile="true">
        <rtps>
            <userTransports>
                <transport_id>udp_only</transport_id>
            </userTransports>
            <useBuiltinTransports>false</useBuiltinTransports>
        </rtps>
    </participant>
</profiles>
EOF

echo "Default SHM files before test:"
ls -lh /dev/shm/fastrtps* 2>/dev/null | head -n 10 || echo "(none)"

for transport in default_auto udp_only; do
  if [[ "$transport" == "udp_only" ]]; then
    export FASTRTPS_DEFAULT_PROFILES_FILE="$UDP_XML"
  else
    unset FASTRTPS_DEFAULT_PROFILES_FILE || true
  fi
  for hz in 10 30; do
    for qos in best_effort reliable; do
      for depth in 1 5 10; do
        # Skip depth != 5 for udp_only to keep runtime focused
        if [[ "$transport" == "udp_only" && "$depth" != "5" ]]; then continue; fi
        pub_flag=""
        [[ "$qos" == "reliable" ]] && pub_flag="--reliable"
        scen="${transport}_${qos}_d${depth}_${hz}Hz"
        "$ROOT/build/bamboviz_test_publisher" --topic /dds_pts --points 1000000 --rate "$hz" \
          --mode preallocated $pub_flag --duration 12 >"$OUT_LOG/dds_pub_${scen}.log" 2>&1 &
        ppid=$!
        sleep 1
        if [[ "$transport" == "default_auto" && "$hz" == "30" && "$qos" == "reliable" && "$depth" == "5" ]]; then
          echo "Active /dev/shm during default_auto 1M@30Hz Reliable:"
          ls -lh /dev/shm/fastrtps* 2>/dev/null | head -n 10 || echo "(none)"
        fi
        "$ROOT/build/bamboviz_ros2_bench" --topic /dds_pts --ablation c3 --qos "$qos" --depth "$depth" \
          --scenario "$scen" --warmup 2 --duration 6 --csv "$DDS_CSV"
        kill "$ppid" 2>/dev/null || true
        wait "$ppid" 2>/dev/null || true
        sleep 0.3
      done
    done
  done
done
unset FASTRTPS_DEFAULT_PROFILES_FILE || true
rm -f "$UDP_XML"

echo "=== PHASE 3.5 ABLATION & DDS DONE ==="

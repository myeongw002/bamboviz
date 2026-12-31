#pragma once

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace bamboviz {

struct FullStats {
    size_t count = 0;
    double mean = 0.0;
    double median = 0.0;
    double stddev = 0.0;
    double p95 = 0.0;
    double p99 = 0.0;
    double max = 0.0;
    double min = 0.0;
};

[[nodiscard]] FullStats compute_full_stats(const std::vector<double>& values);

// Explicit clock domain identifiers to prevent mixing incompatible clocks.
enum class ClockDomain : uint8_t {
    RosTime = 0,
    SystemClock = 1,
    SteadyClock = 2,
    GpuTimestamp = 3,
};

[[nodiscard]] const char* to_string(ClockDomain d);

// Tracks a single message's timestamps across the pipeline on localhost.
// T1–T12 use steady_clock (Linux CLOCK_MONOTONIC) so cross-process differences are valid
// ONLY when both publisher and viewer run on the same host kernel clock.
struct MessageTrace {
    uint64_t pub_seq = 0;
    int64_t ros_stamp_ns = 0;       // ROS Time domain
    int64_t t1_pub_ready_ns = 0;    // SteadyClock
    int64_t t2_pub_begin_ns = 0;    // SteadyClock
    int64_t t3_pub_return_ns = 0;   // SteadyClock
    int64_t t4_cb_begin_ns = 0;     // SteadyClock
    int64_t t5_worker_begin_ns = 0; // SteadyClock
    int64_t t6_parse_end_ns = 0;    // SteadyClock
    int64_t t7_tf_end_ns = 0;       // SteadyClock
    int64_t t8_snap_ready_ns = 0;   // SteadyClock
    int64_t t9_upload_begin_ns = 0; // SteadyClock
    int64_t t10_upload_ret_ns = 0;  // SteadyClock
    int64_t t11_submit_ns = 0;      // SteadyClock
    int64_t t12_gpu_done_ns = 0;    // SteadyClock
    double gpu_exec_ms = -1.0;      // GpuTimestamp
};

struct StageAccounting {
    uint64_t input = 0;
    uint64_t initial_inflight = 0;
    uint64_t output = 0;
    uint64_t dropped = 0;
    uint64_t final_inflight = 0;
    [[nodiscard]] bool balanced() const {
        return (input + initial_inflight) == (output + dropped + final_inflight);
    }
    [[nodiscard]] int64_t delta() const {
        return int64_t(input + initial_inflight) - int64_t(output + dropped + final_inflight);
    }
};

// Bounded ring-backed latency collector (never grows unboundedly during 30-min soak tests).
class PipelineTracker {
public:
    explicit PipelineTracker(size_t max_samples = 4096);

    void set_enabled(bool e) { enabled_ = e; }
    [[nodiscard]] bool enabled() const { return enabled_; }
    void reset();

    void record_trace(const MessageTrace& tr);

    [[nodiscard]] FullStats pub_prep_ms() const { return compute_full_stats(pub_prep_ms_); }
    [[nodiscard]] FullStats pub_block_ms() const { return compute_full_stats(pub_block_ms_); }
    [[nodiscard]] FullStats transport_ms() const { return compute_full_stats(transport_ms_); }
    [[nodiscard]] FullStats worker_queue_ms() const { return compute_full_stats(worker_queue_ms_); }
    [[nodiscard]] FullStats parse_ms() const { return compute_full_stats(parse_ms_); }
    [[nodiscard]] FullStats tf_lookup_ms() const { return compute_full_stats(tf_lookup_ms_); }
    [[nodiscard]] FullStats upload_cpu_ms() const { return compute_full_stats(upload_cpu_ms_); }
    [[nodiscard]] FullStats gpu_exec_ms() const { return compute_full_stats(gpu_exec_ms_); }
    [[nodiscard]] FullStats cb_to_submit_ms() const { return compute_full_stats(cb_to_submit_ms_); }
    [[nodiscard]] FullStats cb_to_gpu_ms() const { return compute_full_stats(cb_to_gpu_ms_); }
    [[nodiscard]] FullStats pub_to_submit_ms() const { return compute_full_stats(pub_to_submit_ms_); }
    [[nodiscard]] FullStats pub_to_gpu_ms() const { return compute_full_stats(pub_to_gpu_ms_); }

    [[nodiscard]] size_t sample_count() const { return total_recorded_; }
    [[nodiscard]] size_t retained_capacity() const { return max_samples_; }

    static int64_t steady_now_ns() {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
    }

private:
    void push_bounded(std::vector<double>& vec, double v);

    bool enabled_ = true;
    size_t max_samples_ = 4096;
    size_t total_recorded_ = 0;

    std::vector<double> pub_prep_ms_;
    std::vector<double> pub_block_ms_;
    std::vector<double> transport_ms_;
    std::vector<double> worker_queue_ms_;
    std::vector<double> parse_ms_;
    std::vector<double> tf_lookup_ms_;
    std::vector<double> upload_cpu_ms_;
    std::vector<double> gpu_exec_ms_;
    std::vector<double> cb_to_submit_ms_;
    std::vector<double> cb_to_gpu_ms_;
    std::vector<double> pub_to_submit_ms_;
    std::vector<double> pub_to_gpu_ms_;
};

} // namespace bamboviz

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace bamboviz {

// Explicit pipeline counters (-1 means not measurable in this execution path).
struct PipelineCounters {
    int64_t generated_messages = -1;
    int64_t received_messages = -1;
    int64_t processed_messages = -1;
    int64_t uploaded_messages = -1;
    int64_t rendered_unique_messages = -1;
    int64_t replaced_messages = -1;
    int64_t invalid_messages = -1;
    int64_t tf_rejected_messages = -1;
    int64_t missed_frame_deadlines = -1;
    int64_t presentation_drops = -1;
};

struct FrameSummary {
    size_t sample_count = 0;
    double duration_s = 0.0;
    double avg_fps = 0.0;
    double avg_frame_ms = 0.0;
    double median_frame_ms = 0.0;
    double p95_frame_ms = 0.0;
    double p99_frame_ms = 0.0;
    double max_frame_ms = 0.0;
    double avg_gpu_ms = -1.0;
    double p95_gpu_ms = -1.0;
    double avg_gpu_copy_ms = -1.0;
    double avg_encode_ms = 0.0;

    // Upload metrics: strictly separated between per-render-frame and per-actual-upload.
    double avg_upload_ms_per_frame = 0.0;
    double avg_upload_ms_per_upload = 0.0;
    double upload_p50_ms = 0.0;
    double upload_p95_ms = 0.0;
    double upload_p99_ms = 0.0;
    double upload_max_ms = 0.0;
    uint64_t upload_count = 0;
    double effective_upload_hz = 0.0;
    double bytes_per_upload = 0.0;
    double upload_bandwidth_mb_s = 0.0;
    uint64_t bytes_uploaded_total = 0;
    double bytes_uploaded_per_frame = 0.0;

    double cpu_percent = 0.0;
    double ram_rss_mb = 0.0;
    double ram_pss_mb = 0.0;
    double gpu_util_percent = -1.0;
    double vram_used_mb = -1.0;
    uint64_t buffer_allocations = 0;
    int64_t missed_frame_deadlines = -1;
    int64_t presentation_drops = -1;
    PipelineCounters pipeline{};
};

struct SystemSnapshot {
    uint64_t proc_cpu_ticks = 0;
    double wall_time_s = 0.0;
    double ram_rss_mb = 0.0;
    double ram_pss_mb = 0.0;
    double gpu_util_percent = -1.0;
    double vram_used_mb = -1.0;
};

struct StatsSummary {
    double mean = 0.0;
    double median = 0.0;
    double p95 = 0.0;
    double p99 = 0.0;
    double max = 0.0;
};

[[nodiscard]] StatsSummary compute_stats(const std::vector<double>& values);

class Profiler {
public:
    Profiler() = default;

    void reset();
    void start_window();
    // Pass upload_occurred=true only on frames that actually submitted a point cloud upload.
    void record_frame(double frame_ms, double encode_ms = 0.0, double upload_ms = 0.0,
                      double gpu_ms = -1.0, uint64_t bytes_uploaded = 0,
                      bool upload_occurred = false, double gpu_copy_ms = -1.0,
                      bool missed_deadline = false);
    void set_pipeline_counters(const PipelineCounters& counters) { pipeline_ = counters; }
    [[nodiscard]] FrameSummary finish_window(uint64_t buffer_allocations = 0,
                                             bool sample_nvidia_smi = true,
                                             bool deadline_measurable = false);

    static SystemSnapshot capture_system(bool sample_nvidia_smi = false);

private:
    SystemSnapshot start_snap_{};
    std::vector<double> frame_ms_{};
    std::vector<double> encode_ms_{};
    std::vector<double> upload_ms_all_frames_{};
    std::vector<double> upload_ms_actual_{};
    std::vector<double> gpu_ms_{};
    std::vector<double> gpu_copy_ms_{};
    uint64_t bytes_uploaded_total_ = 0;
    uint64_t upload_count_ = 0;
    uint64_t missed_deadlines_ = 0;
    size_t total_recorded_ = 0;
    PipelineCounters pipeline_{};
};

} // namespace bamboviz

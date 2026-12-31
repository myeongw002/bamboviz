#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace bamboviz {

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
    double avg_upload_ms = 0.0;
    double avg_encode_ms = 0.0;
    double cpu_percent = 0.0;
    double ram_rss_mb = 0.0;
    double ram_pss_mb = 0.0;
    double gpu_util_percent = -1.0;
    double vram_used_mb = -1.0;
    uint64_t bytes_uploaded_total = 0;
    double bytes_uploaded_per_frame = 0.0;
    uint64_t buffer_allocations = 0;
    uint64_t dropped_frames = 0;
};

struct SystemSnapshot {
    uint64_t proc_cpu_ticks = 0;
    double wall_time_s = 0.0;
    double ram_rss_mb = 0.0;
    double ram_pss_mb = 0.0;
    double gpu_util_percent = -1.0;
    double vram_used_mb = -1.0;
};

class Profiler {
public:
    Profiler() = default;

    void reset();
    void start_window();
    void record_frame(double frame_ms, double encode_ms = 0.0, double upload_ms = 0.0,
                      double gpu_ms = -1.0, uint64_t bytes_uploaded = 0,
                      bool dropped = false);
    [[nodiscard]] FrameSummary finish_window(uint64_t buffer_allocations = 0,
                                             bool sample_nvidia_smi = true);

    static SystemSnapshot capture_system(bool sample_nvidia_smi = false);

private:
    SystemSnapshot start_snap_{};
    std::vector<double> frame_ms_{};
    std::vector<double> encode_ms_{};
    std::vector<double> upload_ms_{};
    std::vector<double> gpu_ms_{};
    uint64_t bytes_uploaded_total_ = 0;
    uint64_t dropped_frames_ = 0;
};

} // namespace bamboviz

#include <bamboviz/profiling/profiler.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <numeric>
#include <sstream>
#include <unistd.h>

namespace bamboviz {

namespace {

double percentile(std::vector<double>& sorted, double p) {
    if (sorted.empty()) return 0.0;
    const double idx = p * double(sorted.size() - 1);
    const size_t lo = static_cast<size_t>(idx);
    const size_t hi = std::min(lo + 1, sorted.size() - 1);
    const double t = idx - double(lo);
    return sorted[lo] * (1.0 - t) + sorted[hi] * t;
}

uint64_t read_proc_cpu_ticks() {
    std::ifstream f("/proc/self/stat");
    if (!f) return 0;
    std::string line;
    std::getline(f, line);
    const auto r = line.rfind(')');
    if (r == std::string::npos) return 0;
    std::istringstream iss(line.substr(r + 2));
    std::string tok;
    for (int i = 0; i < 11; ++i) iss >> tok;
    uint64_t utime = 0, stime = 0;
    iss >> utime >> stime;
    return utime + stime;
}

double read_proc_rss_mb() {
    std::ifstream f("/proc/self/status");
    std::string line;
    while (std::getline(f, line)) {
        if (line.rfind("VmRSS:", 0) == 0) {
            std::istringstream iss(line.substr(6));
            double kb = 0.0;
            iss >> kb;
            return kb / 1024.0;
        }
    }
    return 0.0;
}

double read_proc_pss_mb() {
    std::ifstream f("/proc/self/smaps_rollup");
    std::string line;
    while (std::getline(f, line)) {
        if (line.rfind("Pss:", 0) == 0) {
            std::istringstream iss(line.substr(4));
            double kb = 0.0;
            iss >> kb;
            return kb / 1024.0;
        }
    }
    return 0.0;
}

void sample_nvidia(double& out_util, double& out_vram_mb) {
    out_util = -1.0;
    out_vram_mb = -1.0;
    FILE* pipe = popen("nvidia-smi --query-gpu=utilization.gpu,memory.used --format=csv,noheader,nounits 2>/dev/null", "r");
    if (!pipe) return;
    char buf[128]{};
    if (fgets(buf, sizeof(buf), pipe)) {
        double u = -1.0, m = -1.0;
        if (std::sscanf(buf, "%lf, %lf", &u, &m) == 2) {
            out_util = u;
            out_vram_mb = m;
        }
    }
    pclose(pipe);
}

} // namespace

StatsSummary compute_stats(const std::vector<double>& values) {
    StatsSummary out{};
    if (values.empty()) return out;
    std::vector<double> sorted = values;
    std::sort(sorted.begin(), sorted.end());
    out.mean = std::accumulate(sorted.begin(), sorted.end(), 0.0) / double(sorted.size());
    out.median = percentile(sorted, 0.50);
    out.p95 = percentile(sorted, 0.95);
    out.p99 = percentile(sorted, 0.99);
    out.max = sorted.back();
    return out;
}

SystemSnapshot Profiler::capture_system(bool sample_nvidia_smi) {
    SystemSnapshot s{};
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    s.wall_time_s = std::chrono::duration<double>(now).count();
    s.proc_cpu_ticks = read_proc_cpu_ticks();
    s.ram_rss_mb = read_proc_rss_mb();
    s.ram_pss_mb = read_proc_pss_mb();
    if (sample_nvidia_smi) {
        sample_nvidia(s.gpu_util_percent, s.vram_used_mb);
    }
    return s;
}

void Profiler::reset() {
    frame_ms_.clear();
    encode_ms_.clear();
    upload_ms_all_frames_.clear();
    upload_ms_actual_.clear();
    gpu_ms_.clear();
    gpu_copy_ms_.clear();
    bytes_uploaded_total_ = 0;
    upload_count_ = 0;
    missed_deadlines_ = 0;
    total_recorded_ = 0;
    pipeline_ = PipelineCounters{};
}

void Profiler::start_window() {
    reset();
    start_snap_ = capture_system(false);
}

void Profiler::record_frame(double frame_ms, double encode_ms, double upload_ms,
                            double gpu_ms, uint64_t bytes_uploaded,
                            bool upload_occurred, double gpu_copy_ms,
                            bool missed_deadline) {
    // Cap sample vectors to keep memory strictly bounded during long soak tests.
    constexpr size_t kMaxSamples = 16384;
    auto push_cap = [](std::vector<double>& v, double val, size_t idx) {
        if (v.size() < kMaxSamples) v.push_back(val);
        else v[idx % kMaxSamples] = val;
    };
    const size_t idx = frame_ms_.size() < kMaxSamples ? frame_ms_.size() : (total_recorded_ % kMaxSamples);
    push_cap(frame_ms_, frame_ms, idx);
    push_cap(encode_ms_, encode_ms, idx);
    push_cap(upload_ms_all_frames_, upload_ms, idx);
    ++total_recorded_;
    if (upload_occurred) {
        push_cap(upload_ms_actual_, upload_ms, upload_count_);
        ++upload_count_;
    }
    if (gpu_ms >= 0.0) push_cap(gpu_ms_, gpu_ms, idx);
    if (gpu_copy_ms >= 0.0) push_cap(gpu_copy_ms_, gpu_copy_ms, idx);
    bytes_uploaded_total_ += bytes_uploaded;
    if (missed_deadline) ++missed_deadlines_;
}

FrameSummary Profiler::finish_window(uint64_t buffer_allocations,
                                     bool sample_nvidia_smi,
                                     bool deadline_measurable) {
    const SystemSnapshot end_snap = capture_system(sample_nvidia_smi);
    FrameSummary out{};
    out.sample_count = total_recorded_;
    out.duration_s = std::max(1e-6, end_snap.wall_time_s - start_snap_.wall_time_s);

    const long clk_tck = sysconf(_SC_CLK_TCK);
    if (clk_tck > 0 && end_snap.proc_cpu_ticks >= start_snap_.proc_cpu_ticks) {
        const double cpu_s = double(end_snap.proc_cpu_ticks - start_snap_.proc_cpu_ticks) / double(clk_tck);
        out.cpu_percent = (cpu_s / out.duration_s) * 100.0;
    }

    out.ram_rss_mb = end_snap.ram_rss_mb;
    out.ram_pss_mb = end_snap.ram_pss_mb;
    out.gpu_util_percent = end_snap.gpu_util_percent;
    out.vram_used_mb = end_snap.vram_used_mb;
    out.buffer_allocations = buffer_allocations;
    out.bytes_uploaded_total = bytes_uploaded_total_;
    out.upload_count = upload_count_;
    out.effective_upload_hz = double(upload_count_) / out.duration_s;
    out.bytes_per_upload = upload_count_ > 0 ? double(bytes_uploaded_total_) / double(upload_count_) : 0.0;
    out.upload_bandwidth_mb_s = (double(bytes_uploaded_total_) / (1024.0 * 1024.0)) / out.duration_s;
    out.missed_frame_deadlines = deadline_measurable ? int64_t(missed_deadlines_) : -1;
    out.presentation_drops = -1; // Not directly measurable without compositor present-feedback extension.
    out.pipeline = pipeline_;

    if (!frame_ms_.empty()) {
        const StatsSummary fs = compute_stats(frame_ms_);
        out.avg_frame_ms = fs.mean;
        out.avg_fps = double(total_recorded_) / out.duration_s;
        out.median_frame_ms = fs.median;
        out.p95_frame_ms = fs.p95;
        out.p99_frame_ms = fs.p99;
        out.max_frame_ms = fs.max;
        out.bytes_uploaded_per_frame = double(bytes_uploaded_total_) / double(total_recorded_);
    }
    if (!encode_ms_.empty()) {
        out.avg_encode_ms = std::accumulate(encode_ms_.begin(), encode_ms_.end(), 0.0) / double(encode_ms_.size());
    }
    if (!upload_ms_all_frames_.empty()) {
        out.avg_upload_ms_per_frame = std::accumulate(upload_ms_all_frames_.begin(), upload_ms_all_frames_.end(), 0.0) /
                                      double(upload_ms_all_frames_.size());
    }
    if (!upload_ms_actual_.empty()) {
        const StatsSummary us = compute_stats(upload_ms_actual_);
        out.avg_upload_ms_per_upload = us.mean;
        out.upload_p50_ms = us.median;
        out.upload_p95_ms = us.p95;
        out.upload_p99_ms = us.p99;
        out.upload_max_ms = us.max;
    }
    if (!gpu_ms_.empty()) {
        const StatsSummary gs = compute_stats(gpu_ms_);
        out.avg_gpu_ms = gs.mean;
        out.p95_gpu_ms = gs.p95;
    }
    if (!gpu_copy_ms_.empty()) {
        out.avg_gpu_copy_ms = std::accumulate(gpu_copy_ms_.begin(), gpu_copy_ms_.end(), 0.0) /
                              double(gpu_copy_ms_.size());
    }
    return out;
}

} // namespace bamboviz

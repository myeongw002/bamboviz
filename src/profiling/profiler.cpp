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
    // Skip fields 3..13 (11 fields), then read utime (14) + stime (15).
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
    upload_ms_.clear();
    gpu_ms_.clear();
    bytes_uploaded_total_ = 0;
    dropped_frames_ = 0;
}

void Profiler::start_window() {
    reset();
    start_snap_ = capture_system(false);
}

void Profiler::record_frame(double frame_ms, double encode_ms, double upload_ms,
                            double gpu_ms, uint64_t bytes_uploaded, bool dropped) {
    frame_ms_.push_back(frame_ms);
    encode_ms_.push_back(encode_ms);
    upload_ms_.push_back(upload_ms);
    if (gpu_ms >= 0.0) gpu_ms_.push_back(gpu_ms);
    bytes_uploaded_total_ += bytes_uploaded;
    if (dropped) ++dropped_frames_;
}

FrameSummary Profiler::finish_window(uint64_t buffer_allocations, bool sample_nvidia_smi) {
    const SystemSnapshot end_snap = capture_system(sample_nvidia_smi);
    FrameSummary out{};
    out.sample_count = frame_ms_.size();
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
    out.bytes_uploaded_total = bytes_uploaded_total_;
    out.buffer_allocations = buffer_allocations;
    out.dropped_frames = dropped_frames_;

    if (!frame_ms_.empty()) {
        std::vector<double> sorted = frame_ms_;
        std::sort(sorted.begin(), sorted.end());
        const double sum = std::accumulate(sorted.begin(), sorted.end(), 0.0);
        out.avg_frame_ms = sum / double(sorted.size());
        out.avg_fps = double(sorted.size()) / out.duration_s;
        out.median_frame_ms = percentile(sorted, 0.50);
        out.p95_frame_ms = percentile(sorted, 0.95);
        out.p99_frame_ms = percentile(sorted, 0.99);
        out.max_frame_ms = sorted.back();
        out.bytes_uploaded_per_frame = double(bytes_uploaded_total_) / double(sorted.size());
    }
    if (!encode_ms_.empty()) {
        out.avg_encode_ms = std::accumulate(encode_ms_.begin(), encode_ms_.end(), 0.0) / double(encode_ms_.size());
    }
    if (!upload_ms_.empty()) {
        out.avg_upload_ms = std::accumulate(upload_ms_.begin(), upload_ms_.end(), 0.0) / double(upload_ms_.size());
    }
    if (!gpu_ms_.empty()) {
        std::vector<double> gs = gpu_ms_;
        std::sort(gs.begin(), gs.end());
        out.avg_gpu_ms = std::accumulate(gs.begin(), gs.end(), 0.0) / double(gs.size());
        out.p95_gpu_ms = percentile(gs, 0.95);
    }
    return out;
}

} // namespace bamboviz

#include <bamboviz/profiling/pipeline_tracker.hpp>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace bamboviz {

const char* to_string(ClockDomain d) {
    switch (d) {
        case ClockDomain::RosTime: return "ROS";
        case ClockDomain::SystemClock: return "System";
        case ClockDomain::SteadyClock: return "Steady";
        case ClockDomain::GpuTimestamp: return "GPU";
    }
    return "Unknown";
}

FullStats compute_full_stats(const std::vector<double>& values) {
    FullStats out{};
    if (values.empty()) return out;
    std::vector<double> sorted = values;
    std::sort(sorted.begin(), sorted.end());
    out.count = sorted.size();
    out.min = sorted.front();
    out.max = sorted.back();
    out.mean = std::accumulate(sorted.begin(), sorted.end(), 0.0) / double(sorted.size());
    double var = 0.0;
    for (double v : sorted) {
        const double d = v - out.mean;
        var += d * d;
    }
    out.stddev = sorted.size() > 1 ? std::sqrt(var / double(sorted.size() - 1)) : 0.0;
    auto pct = [&](double p) {
        const double idx = p * double(sorted.size() - 1);
        const size_t lo = size_t(idx);
        const size_t hi = std::min(lo + 1, sorted.size() - 1);
        const double t = idx - double(lo);
        return sorted[lo] * (1.0 - t) + sorted[hi] * t;
    };
    out.median = pct(0.50);
    out.p95 = pct(0.95);
    out.p99 = pct(0.99);
    return out;
}

PipelineTracker::PipelineTracker(size_t max_samples) : max_samples_(max_samples) {
    pub_prep_ms_.reserve(std::min<size_t>(max_samples_, 1024));
    transport_ms_.reserve(std::min<size_t>(max_samples_, 1024));
    cb_to_submit_ms_.reserve(std::min<size_t>(max_samples_, 1024));
}

void PipelineTracker::reset() {
    total_recorded_ = 0;
    pub_prep_ms_.clear();
    pub_block_ms_.clear();
    transport_ms_.clear();
    worker_queue_ms_.clear();
    parse_ms_.clear();
    tf_lookup_ms_.clear();
    upload_cpu_ms_.clear();
    gpu_exec_ms_.clear();
    cb_to_submit_ms_.clear();
    cb_to_gpu_ms_.clear();
    pub_to_submit_ms_.clear();
    pub_to_gpu_ms_.clear();
}

void PipelineTracker::push_bounded(std::vector<double>& vec, double v) {
    if (vec.size() < max_samples_) {
        vec.push_back(v);
    } else if (max_samples_ > 0) {
        // Ring-overwrite oldest slot so memory is strictly bounded during long soak tests.
        vec[total_recorded_ % max_samples_] = v;
    }
}

void PipelineTracker::record_trace(const MessageTrace& tr) {
    if (!enabled_) return;
    auto diff_ms = [](int64_t end_ns, int64_t start_ns) {
        return double(end_ns - start_ns) * 1e-6;
    };
    if (tr.t1_pub_ready_ns > 0 && tr.t2_pub_begin_ns >= tr.t1_pub_ready_ns)
        push_bounded(pub_prep_ms_, diff_ms(tr.t2_pub_begin_ns, tr.t1_pub_ready_ns));
    if (tr.t2_pub_begin_ns > 0 && tr.t3_pub_return_ns >= tr.t2_pub_begin_ns)
        push_bounded(pub_block_ms_, diff_ms(tr.t3_pub_return_ns, tr.t2_pub_begin_ns));
    if (tr.t2_pub_begin_ns > 0 && tr.t4_cb_begin_ns >= tr.t2_pub_begin_ns)
        push_bounded(transport_ms_, diff_ms(tr.t4_cb_begin_ns, tr.t2_pub_begin_ns));
    if (tr.t4_cb_begin_ns > 0 && tr.t5_worker_begin_ns >= tr.t4_cb_begin_ns)
        push_bounded(worker_queue_ms_, diff_ms(tr.t5_worker_begin_ns, tr.t4_cb_begin_ns));
    if (tr.t5_worker_begin_ns > 0 && tr.t6_parse_end_ns >= tr.t5_worker_begin_ns)
        push_bounded(parse_ms_, diff_ms(tr.t6_parse_end_ns, tr.t5_worker_begin_ns));
    if (tr.t6_parse_end_ns > 0 && tr.t7_tf_end_ns >= tr.t6_parse_end_ns)
        push_bounded(tf_lookup_ms_, diff_ms(tr.t7_tf_end_ns, tr.t6_parse_end_ns));
    if (tr.t9_upload_begin_ns > 0 && tr.t10_upload_ret_ns >= tr.t9_upload_begin_ns)
        push_bounded(upload_cpu_ms_, diff_ms(tr.t10_upload_ret_ns, tr.t9_upload_begin_ns));
    if (tr.gpu_exec_ms >= 0.0)
        push_bounded(gpu_exec_ms_, tr.gpu_exec_ms);
    if (tr.t4_cb_begin_ns > 0 && tr.t11_submit_ns >= tr.t4_cb_begin_ns)
        push_bounded(cb_to_submit_ms_, diff_ms(tr.t11_submit_ns, tr.t4_cb_begin_ns));
    if (tr.t4_cb_begin_ns > 0 && tr.t12_gpu_done_ns >= tr.t4_cb_begin_ns)
        push_bounded(cb_to_gpu_ms_, diff_ms(tr.t12_gpu_done_ns, tr.t4_cb_begin_ns));
    if (tr.t2_pub_begin_ns > 0 && tr.t11_submit_ns >= tr.t2_pub_begin_ns)
        push_bounded(pub_to_submit_ms_, diff_ms(tr.t11_submit_ns, tr.t2_pub_begin_ns));
    if (tr.t2_pub_begin_ns > 0 && tr.t12_gpu_done_ns >= tr.t2_pub_begin_ns)
        push_bounded(pub_to_gpu_ms_, diff_ms(tr.t12_gpu_done_ns, tr.t2_pub_begin_ns));
    ++total_recorded_;
}

} // namespace bamboviz

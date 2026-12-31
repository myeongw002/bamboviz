#include <bamboviz/ros2/ros2_bridge.hpp>

#include <Eigen/Geometry>
#include <tf2_eigen/tf2_eigen.hpp>

#include <algorithm>
#include <sstream>

namespace bamboviz::ros2 {

const char* to_string(QosPreset preset) {
    switch (preset) {
        case QosPreset::Auto: return "Auto";
        case QosPreset::SensorData: return "SensorData (BE)";
        case QosPreset::ReliableVolatile: return "Reliable/Volatile";
        case QosPreset::ReliableTransientLocal: return "Reliable/Transient";
        case QosPreset::BestEffortVolatile: return "BestEffort/Volatile";
    }
    return "Auto";
}

Ros2Bridge::~Ros2Bridge() {
    shutdown();
}

bool Ros2Bridge::init(const std::string& node_name, std::string* error) {
    shutdown();
    try {
        if (!rclcpp::ok()) {
            int argc = 0;
            char** argv = nullptr;
            rclcpp::init(argc, argv);
            owns_rclcpp_init_ = true;
        }
        node_ = std::make_shared<rclcpp::Node>(node_name);
        executor_ = std::make_shared<rclcpp::executors::SingleThreadedExecutor>();
        executor_->add_node(node_);

        tf_buffer_ = std::make_shared<tf2_ros::Buffer>(node_->get_clock());
        tf_listener_ = std::make_shared<tf2_ros::TransformListener>(*tf_buffer_, node_, false);

        rate_t0_ = std::chrono::steady_clock::now();
        stop_worker_.store(false, std::memory_order_release);
        running_.store(true, std::memory_order_release);

        worker_thread_ = std::thread(&Ros2Bridge::worker_loop, this);
        exec_thread_ = std::thread(&Ros2Bridge::executor_loop, this);
        return true;
    } catch (const std::exception& e) {
        if (error) *error = e.what();
        shutdown();
        return false;
    }
}

void Ros2Bridge::shutdown() {
    const bool was_running = running_.exchange(false, std::memory_order_acq_rel);
    stop_worker_.store(true, std::memory_order_release);
    raw_cv_.notify_all();

    if (sub_) {
        sub_.reset();
    }
    if (executor_) {
        executor_->cancel();
    }
    if (worker_thread_.joinable()) {
        worker_thread_.join();
    }
    if (exec_thread_.joinable()) {
        exec_thread_.join();
    }
    tf_listener_.reset();
    tf_buffer_.reset();
    if (executor_ && node_) {
        executor_->remove_node(node_);
    }
    executor_.reset();
    node_.reset();
    if (was_running && owns_rclcpp_init_ && rclcpp::ok()) {
        rclcpp::shutdown();
        owns_rclcpp_init_ = false;
    }
}

void Ros2Bridge::executor_loop() {
    while (running_.load(std::memory_order_acquire) && rclcpp::ok()) {
        executor_->spin_some(std::chrono::milliseconds(10));
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

std::vector<TopicEntry> Ros2Bridge::discover_topics(bool only_pointcloud2) {
    std::vector<TopicEntry> out;
    if (!node_) return out;
    const auto map = node_->get_topic_names_and_types();
    for (const auto& [name, types] : map) {
        if (types.empty()) continue;
        const bool is_pc2 = std::find(types.begin(), types.end(), "sensor_msgs/msg/PointCloud2") != types.end();
        if (only_pointcloud2 && !is_pc2) continue;

        TopicEntry e;
        e.name = name;
        e.type = types.front();
        e.is_pointcloud2 = is_pc2;
        e.publisher_count = node_->count_publishers(name);
        e.subscriber_count = node_->count_subscribers(name);
        const auto pubs = node_->get_publishers_info_by_topic(name);
        if (!pubs.empty()) {
            const auto& pq = pubs.front().qos_profile();
            const bool rel = (pq.reliability() == rclcpp::ReliabilityPolicy::Reliable);
            const bool trans = (pq.durability() == rclcpp::DurabilityPolicy::TransientLocal);
            e.qos_summary = std::string(rel ? "Reliable" : "BestEffort") + "/" +
                            (trans ? "Transient" : "Volatile");
        } else {
            e.qos_summary = "N/A";
        }
        out.push_back(std::move(e));
    }
    std::sort(out.begin(), out.end(), [](const TopicEntry& a, const TopicEntry& b) {
        if (a.is_pointcloud2 != b.is_pointcloud2) return a.is_pointcloud2 > b.is_pointcloud2;
        return a.name < b.name;
    });
    return out;
}

std::vector<std::string> Ros2Bridge::discover_frames() {
    std::vector<std::string> frames;
    if (!tf_buffer_) return frames;
    tf_buffer_->_getFrameStrings(frames);
    std::sort(frames.begin(), frames.end());
    return frames;
}

rclcpp::QoS Ros2Bridge::resolve_qos(const std::string& topic, QosPreset preset, uint32_t depth,
                                    std::string& summary_out, bool& compat_out) {
    compat_out = true;
    summary_out.clear();
    rclcpp::QoS q(std::max<uint32_t>(1, depth));
    q.keep_last(std::max<uint32_t>(1, depth));

    const auto pubs = node_ ? node_->get_publishers_info_by_topic(topic) : std::vector<rclcpp::TopicEndpointInfo>{};

    switch (preset) {
        case QosPreset::Auto:
            if (!pubs.empty()) {
                const auto& pq = pubs.front().qos_profile();
                if (pq.reliability() == rclcpp::ReliabilityPolicy::BestEffort) {
                    q.best_effort();
                } else {
                    q.reliable();
                }
                if (pq.durability() == rclcpp::DurabilityPolicy::TransientLocal) {
                    q.transient_local();
                } else {
                    q.durability_volatile();
                }
            } else {
                q.best_effort().durability_volatile();
            }
            break;
        case QosPreset::SensorData:
            q = rclcpp::SensorDataQoS().keep_last(std::max<uint32_t>(1, depth));
            break;
        case QosPreset::ReliableVolatile:
            q.reliable().durability_volatile();
            break;
        case QosPreset::ReliableTransientLocal:
            q.reliable().transient_local();
            break;
        case QosPreset::BestEffortVolatile:
            q.best_effort().durability_volatile();
            break;
    }

    if (!pubs.empty()) {
        const auto& pq = pubs.front().qos_profile();
        if (pq.reliability() == rclcpp::ReliabilityPolicy::BestEffort &&
            q.get_rmw_qos_profile().reliability == RMW_QOS_POLICY_RELIABILITY_RELIABLE) {
            compat_out = false;
            summary_out = "INCOMPATIBLE: Publisher is BestEffort, Sub is Reliable";
        }
        if (pq.durability() == rclcpp::DurabilityPolicy::Volatile &&
            q.get_rmw_qos_profile().durability == RMW_QOS_POLICY_DURABILITY_TRANSIENT_LOCAL) {
            compat_out = false;
            summary_out = "INCOMPATIBLE: Publisher is Volatile, Sub is TransientLocal";
        }
    }
    return q;
}

bool Ros2Bridge::subscribe_pointcloud(const std::string& topic, QosPreset qos_preset,
                                      uint32_t depth, std::string* error) {
    if (!node_ || topic.empty()) {
        if (error) *error = "ROS2 node not initialized or empty topic";
        return false;
    }
    unsubscribe();
    reset_stats();

    std::string warning;
    bool compatible = true;
    const rclcpp::QoS qos = resolve_qos(topic, qos_preset, depth, warning, compatible);

    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        active_topic_ = topic;
        qos_warning_ = compatible ? "" : warning;
        last_error_.clear();
    }

    try {
        sub_ = node_->create_subscription<sensor_msgs::msg::PointCloud2>(
            topic, qos,
            [this](sensor_msgs::msg::PointCloud2::ConstSharedPtr msg) {
                on_pointcloud_msg(std::move(msg));
            });
        return true;
    } catch (const std::exception& e) {
        if (error) *error = e.what();
        std::lock_guard<std::mutex> lock(state_mutex_);
        last_error_ = e.what();
        return false;
    }
}

void Ros2Bridge::unsubscribe() {
    sub_.reset();
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        active_topic_.clear();
        qos_warning_.clear();
    }
    {
        std::lock_guard<std::mutex> lock(snap_mutex_);
        latest_snap_.reset();
    }
}

void Ros2Bridge::set_fixed_frame(const std::string& frame) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    fixed_frame_ = frame;
}

std::string Ros2Bridge::fixed_frame() const {
    std::lock_guard<std::mutex> lock(state_mutex_);
    return fixed_frame_;
}

void Ros2Bridge::on_pointcloud_msg(sensor_msgs::msg::PointCloud2::ConstSharedPtr msg) {
    const auto now = std::chrono::steady_clock::now();
    received_count_.fetch_add(1, std::memory_order_relaxed);
    bytes_received_.fetch_add(msg->data.size(), std::memory_order_relaxed);
    const uint64_t seq = seq_gen_.fetch_add(1, std::memory_order_relaxed) + 1;

    {
        std::lock_guard<std::mutex> lock(raw_mutex_);
        if (raw_has_new_) {
            // Overwrite older unprocessed message (Latest-Frame policy).
            replaced_count_.fetch_add(1, std::memory_order_relaxed);
        }
        raw_slot_.msg = std::move(msg);
        raw_slot_.callback_tp = now;
        raw_slot_.seq = seq;
        raw_has_new_ = true;
    }
    raw_cv_.notify_one();
}

void Ros2Bridge::worker_loop() {
    while (!stop_worker_.load(std::memory_order_acquire)) {
        RawSlot slot;
        {
            std::unique_lock<std::mutex> lock(raw_mutex_);
            raw_cv_.wait_for(lock, std::chrono::milliseconds(50), [&]() {
                return raw_has_new_ || stop_worker_.load(std::memory_order_acquire);
            });
            if (stop_worker_.load(std::memory_order_acquire)) break;
            if (!raw_has_new_ || !raw_slot_.msg) continue;
            slot = std::move(raw_slot_);
            raw_has_new_ = false;
        }

        const auto proc_start = std::chrono::steady_clock::now();
        ParseResult parsed = PointCloud2Parser::parse(*slot.msg, false);
        if (!parsed.ok) {
            invalid_count_.fetch_add(1, std::memory_order_relaxed);
            std::lock_guard<std::mutex> lock(state_mutex_);
            last_error_ = parsed.error;
            continue;
        }

        auto snap = std::make_shared<ProcessedCloudSnapshot>();
        snap->sequence_id = slot.seq;
        snap->msg_stamp_ns = rclcpp::Time(slot.msg->header.stamp).nanoseconds();
        snap->frame_id = slot.msg->header.frame_id;
        snap->callback_tp = slot.callback_tp;
        snap->proc_start_tp = proc_start;
        snap->parse_ms = parsed.parse_ms;
        snap->path = parsed.path;
        snap->layout = parsed.layout;

        if (parsed.path == ParsePath::Direct) {
            snap->raw_msg = slot.msg;
            snap->gpu_bytes = parsed.gpu_bytes;
        } else {
            snap->repacked = std::move(parsed.repacked);
            snap->gpu_bytes = std::span<const uint8_t>(snap->repacked.data(), snap->repacked.size());
        }

        // Non-blocking TF2 lookup at message timestamp (with explicit Latest TF fallback).
        const std::string fixed = fixed_frame();
        if (!fixed.empty() && !snap->frame_id.empty() && fixed != snap->frame_id && tf_buffer_) {
            try {
                const auto stamp = rclcpp::Time(slot.msg->header.stamp);
                const auto ts = tf_buffer_->lookupTransform(fixed, snap->frame_id, stamp);
                const Eigen::Isometry3d iso = tf2::transformToEigen(ts.transform);
                const Eigen::Matrix4f m = iso.matrix().cast<float>();
                for (int col = 0; col < 4; ++col) {
                    for (int row = 0; row < 4; ++row) {
                        snap->tf_matrix[col * 4 + row] = m(row, col);
                    }
                }
                snap->tf_ok = true;
                snap->tf_fallback_latest = false;
                snap->tf_status = "OK (Exact Stamp)";
            } catch (const tf2::TransformException& ex) {
                // Fallback to latest available TF (explicitly flagged).
                try {
                    const auto ts = tf_buffer_->lookupTransform(fixed, snap->frame_id, tf2::TimePointZero);
                    const Eigen::Isometry3d iso = tf2::transformToEigen(ts.transform);
                    const Eigen::Matrix4f m = iso.matrix().cast<float>();
                    for (int col = 0; col < 4; ++col) {
                        for (int row = 0; row < 4; ++row) {
                            snap->tf_matrix[col * 4 + row] = m(row, col);
                        }
                    }
                    snap->tf_ok = true;
                    snap->tf_fallback_latest = true;
                    snap->tf_status = "FALLBACK (Latest TF)";
                } catch (const tf2::TransformException& ex2) {
                    tf_rejected_count_.fetch_add(1, std::memory_order_relaxed);
                    snap->tf_ok = false;
                    snap->tf_fallback_latest = false;
                    snap->tf_status = std::string("MISSING TF: ") + ex2.what();
                }
            }
        } else {
            snap->tf_ok = true;
            snap->tf_fallback_latest = false;
            snap->tf_status = (fixed == snap->frame_id || snap->frame_id.empty()) ? "OK (Same Frame)" : "OK (No TF)";
        }

        snap->proc_end_tp = std::chrono::steady_clock::now();
        last_parse_ms_.store(parsed.parse_ms, std::memory_order_relaxed);
        processed_count_.fetch_add(1, std::memory_order_relaxed);

        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            tf_status_ = snap->tf_status;
            last_path_ = snap->path;
        }
        {
            std::lock_guard<std::mutex> lock(snap_mutex_);
            latest_snap_ = std::move(snap);
        }
    }
}

std::shared_ptr<const ProcessedCloudSnapshot> Ros2Bridge::take_latest_snapshot(uint64_t last_seq) {
    std::lock_guard<std::mutex> lock(snap_mutex_);
    if (!latest_snap_ || latest_snap_->sequence_id <= last_seq) return nullptr;
    return latest_snap_;
}

Ros2Stats Ros2Bridge::stats() const {
    Ros2Stats out;
    const uint64_t rx = received_count_.load(std::memory_order_relaxed);
    const uint64_t bytes = bytes_received_.load(std::memory_order_relaxed);
    out.received_count = rx;
    out.processed_count = processed_count_.load(std::memory_order_relaxed);
    out.replaced_count = replaced_count_.load(std::memory_order_relaxed);
    out.invalid_count = invalid_count_.load(std::memory_order_relaxed);
    out.tf_rejected_count = tf_rejected_count_.load(std::memory_order_relaxed);
    out.bytes_received = bytes;
    out.last_parse_ms = last_parse_ms_.load(std::memory_order_relaxed);

    {
        std::lock_guard<std::mutex> lock(rate_mutex_);
        const auto now = std::chrono::steady_clock::now();
        const double dt = std::chrono::duration<double>(now - rate_t0_).count();
        if (dt >= 0.4) {
            cached_hz_ = double(rx - rate_prev_msgs_) / dt;
            cached_mb_s_ = (double(bytes - rate_prev_bytes_) / (1024.0 * 1024.0)) / dt;
            rate_prev_msgs_ = rx;
            rate_prev_bytes_ = bytes;
            rate_t0_ = now;
        }
        out.input_hz = cached_hz_;
        out.bandwidth_mb_s = cached_mb_s_;
    }

    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        out.active_topic = active_topic_;
        out.qos_warning = qos_warning_;
        out.last_error = last_error_;
        out.tf_status = tf_status_;
        out.last_path = last_path_;
    }
    return out;
}

void Ros2Bridge::reset_stats() {
    received_count_.store(0, std::memory_order_relaxed);
    processed_count_.store(0, std::memory_order_relaxed);
    replaced_count_.store(0, std::memory_order_relaxed);
    invalid_count_.store(0, std::memory_order_relaxed);
    tf_rejected_count_.store(0, std::memory_order_relaxed);
    bytes_received_.store(0, std::memory_order_relaxed);
    last_parse_ms_.store(0.0, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(rate_mutex_);
    rate_t0_ = std::chrono::steady_clock::now();
    rate_prev_msgs_ = 0;
    rate_prev_bytes_ = 0;
    cached_hz_ = 0.0;
    cached_mb_s_ = 0.0;
}

} // namespace bamboviz::ros2

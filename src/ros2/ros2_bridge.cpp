#include <bamboviz/ros2/ros2_bridge.hpp>

#include <Eigen/Geometry>
#include <tf2_eigen/tf2_eigen.hpp>

#include <algorithm>
#include <cctype>
#include <sstream>

namespace bamboviz::ros2 {

namespace {

bool is_invalid_frame_id(const std::string& f) {
    if (f.empty()) return true;
    for (unsigned char c : f) {
        if (std::isspace(c) || c < 0x20 || c == 0x7f) return true;
    }
    return false;
}

TfFailureReason classify_tf_exception(const std::string& msg) {
    std::string lower;
    lower.reserve(msg.size());
    for (unsigned char c : msg) lower.push_back(char(std::tolower(c)));
    if (lower.find("extrapolation") != std::string::npos) {
        if (lower.find("into the past") != std::string::npos || lower.find("before") != std::string::npos) {
            return TfFailureReason::ExtrapolationPast;
        }
        if (lower.find("into the future") != std::string::npos || lower.find("after") != std::string::npos) {
            return TfFailureReason::ExtrapolationFuture;
        }
        return TfFailureReason::ExtrapolationPast;
    }
    if (lower.find("does not exist") != std::string::npos ||
        lower.find("not part of the same tree") != std::string::npos ||
        lower.find("could not find a connection") != std::string::npos ||
        lower.find("invalid frame") != std::string::npos) {
        return TfFailureReason::MissingTransform;
    }
    return TfFailureReason::LookupException;
}

std::array<float, 16> transform_to_col_major(const geometry_msgs::msg::TransformStamped& ts) {
    const Eigen::Isometry3d iso = tf2::transformToEigen(ts.transform);
    const Eigen::Matrix4f m = iso.matrix().cast<float>();
    std::array<float, 16> out{};
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            out[col * 4 + row] = m(row, col);
        }
    }
    return out;
}

} // namespace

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

const char* to_string(TransformPolicy policy) {
    switch (policy) {
        case TransformPolicy::ExactTimestamp: return "ExactTimestamp";
        case TransformPolicy::BoundedWait: return "BoundedWait";
        case TransformPolicy::LatestFallback: return "LatestFallback";
        case TransformPolicy::RejectInvalid: return "RejectInvalid";
    }
    return "ExactTimestamp";
}

const char* to_string(TfFailureReason reason) {
    switch (reason) {
        case TfFailureReason::None: return "None";
        case TfFailureReason::MissingTransform: return "MissingTransform";
        case TfFailureReason::ExtrapolationPast: return "ExtrapolationPast";
        case TfFailureReason::ExtrapolationFuture: return "ExtrapolationFuture";
        case TfFailureReason::InvalidFrameId: return "InvalidFrameId";
        case TfFailureReason::EmptyFrameId: return "EmptyFrameId";
        case TfFailureReason::LookupException: return "LookupException";
    }
    return "Unknown";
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
        tf_buffer_->setUsingDedicatedThread(true);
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
    subscription_epoch_.fetch_add(1, std::memory_order_acq_rel);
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

    const uint64_t new_epoch = subscription_epoch_.fetch_add(1, std::memory_order_acq_rel) + 1;
    std::string warning;
    bool compatible = true;
    const rclcpp::QoS qos = resolve_qos(topic, qos_preset, depth, warning, compatible);

    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        active_topic_ = topic;
        qos_warning_ = compatible ? "" : warning;
        last_error_.clear();
        tf_status_ = "Waiting for message";
        last_tf_reason_ = TfFailureReason::None;
        tf_stale_ = false;
        has_valid_tf_ = false;
    }

    try {
        sub_ = node_->create_subscription<sensor_msgs::msg::PointCloud2>(
            topic, qos,
            [this, new_epoch, topic](sensor_msgs::msg::PointCloud2::ConstSharedPtr msg) {
                on_pointcloud_msg(std::move(msg), new_epoch, topic);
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
    subscription_epoch_.fetch_add(1, std::memory_order_acq_rel);
    sub_.reset();
    {
        std::lock_guard<std::mutex> lock(raw_mutex_);
        raw_slot_ = RawSlot{};
        raw_has_new_ = false;
    }
    {
        std::lock_guard<std::mutex> lock(snap_mutex_);
        latest_snap_.reset();
        last_consumed_seq_ = 0;
    }
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        active_topic_.clear();
        qos_warning_.clear();
        tf_status_ = "N/A";
        last_tf_reason_ = TfFailureReason::None;
        tf_stale_ = false;
        has_valid_tf_ = false;
    }
}

void Ros2Bridge::set_fixed_frame(const std::string& frame) {
    frame_epoch_.fetch_add(1, std::memory_order_acq_rel);
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        fixed_frame_ = frame;
        tf_stale_ = false;
        has_valid_tf_ = false;
    }
    {
        std::lock_guard<std::mutex> lock(snap_mutex_);
        latest_snap_.reset();
    }
}

std::string Ros2Bridge::fixed_frame() const {
    std::lock_guard<std::mutex> lock(state_mutex_);
    return fixed_frame_;
}

void Ros2Bridge::set_transform_policy(TransformPolicy policy, uint32_t bounded_wait_ms) {
    tf_policy_.store(static_cast<uint8_t>(policy), std::memory_order_release);
    tf_wait_ms_.store(std::min<uint32_t>(bounded_wait_ms, 500u), std::memory_order_release);
}

TransformPolicy Ros2Bridge::transform_policy() const {
    return static_cast<TransformPolicy>(tf_policy_.load(std::memory_order_acquire));
}

void Ros2Bridge::set_on_snapshot_callback(std::function<void()> cb) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    on_snapshot_cb_ = std::move(cb);
}

void Ros2Bridge::on_pointcloud_msg(sensor_msgs::msg::PointCloud2::ConstSharedPtr msg,
                                   uint64_t cb_epoch, std::string cb_topic) {
    const auto now = std::chrono::steady_clock::now();
    // Drop callbacks belonging to a superseded subscription immediately.
    if (cb_epoch != subscription_epoch_.load(std::memory_order_acquire)) {
        epoch_discarded_count_.fetch_add(1, std::memory_order_relaxed);
        return;
    }

    received_count_.fetch_add(1, std::memory_order_relaxed);
    bytes_received_.fetch_add(msg->data.size(), std::memory_order_relaxed);

    const int64_t stamp_ns = rclcpp::Time(msg->header.stamp).nanoseconds();
    const int64_t prev_stamp = last_rx_stamp_ns_.exchange(stamp_ns, std::memory_order_relaxed);
    if (stamp_ns != 0 && stamp_ns == prev_stamp) {
        duplicate_stamp_count_.fetch_add(1, std::memory_order_relaxed);
    } else {
        unique_received_count_.fetch_add(1, std::memory_order_relaxed);
    }

    const uint64_t seq = seq_gen_.fetch_add(1, std::memory_order_relaxed) + 1;
    accepted_count_.fetch_add(1, std::memory_order_relaxed);

    {
        std::lock_guard<std::mutex> lock(raw_mutex_);
        if (cb_epoch != subscription_epoch_.load(std::memory_order_acquire)) {
            epoch_discarded_count_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        if (raw_has_new_) {
            replaced_count_.fetch_add(1, std::memory_order_relaxed);
        }
        raw_slot_.msg = std::move(msg);
        raw_slot_.callback_tp = now;
        raw_slot_.seq = seq;
        raw_slot_.epoch = cb_epoch;
        raw_slot_.source_topic = std::move(cb_topic);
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

        const uint64_t cur_epoch = subscription_epoch_.load(std::memory_order_acquire);
        const uint64_t cur_frame_epoch = frame_epoch_.load(std::memory_order_acquire);
        if (slot.epoch != cur_epoch) {
            epoch_discarded_count_.fetch_add(1, std::memory_order_relaxed);
            continue;
        }

        const auto proc_start = std::chrono::steady_clock::now();
        if (!enable_parsing_.load(std::memory_order_acquire)) {
            processed_count_.fetch_add(1, std::memory_order_relaxed);
            continue;
        }

        parse_started_count_.fetch_add(1, std::memory_order_relaxed);
        ParseResult parsed = PointCloud2Parser::parse(*slot.msg, false);
        const auto parse_end = std::chrono::steady_clock::now();
        if (!parsed.ok) {
            invalid_count_.fetch_add(1, std::memory_order_relaxed);
            std::lock_guard<std::mutex> lock(state_mutex_);
            last_error_ = parsed.error;
            continue;
        }
        parse_completed_count_.fetch_add(1, std::memory_order_relaxed);

        auto snap = std::make_shared<ProcessedCloudSnapshot>();
        snap->sequence_id = slot.seq;
        snap->subscription_epoch = slot.epoch;
        snap->msg_stamp_ns = rclcpp::Time(slot.msg->header.stamp).nanoseconds();
        snap->source_topic = slot.source_topic;
        snap->frame_id = slot.msg->header.frame_id;
        snap->fixed_frame = fixed_frame();
        snap->callback_tp = slot.callback_tp;
        snap->proc_start_tp = proc_start;
        snap->parse_end_tp = parse_end;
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

        // TF2 resolution on Worker Thread ONLY (never blocks GUI main thread).
        const auto tf_start = std::chrono::steady_clock::now();
        const TransformPolicy policy = transform_policy();
        const uint32_t wait_ms = tf_wait_ms_.load(std::memory_order_acquire);
        const bool do_tf = enable_tf_lookup_.load(std::memory_order_acquire);

        if (!do_tf) {
            snap->tf_ok = true;
            snap->tf_reason = TfFailureReason::None;
            snap->tf_status = "OK (TF disabled)";
            tf_exact_count_.fetch_add(1, std::memory_order_relaxed);
        } else if (snap->frame_id.empty()) {
            // Do NOT apply Identity arbitrarily for empty frame IDs.
            snap->tf_ok = false;
            snap->tf_reason = TfFailureReason::EmptyFrameId;
            snap->tf_status = "REJECTED: Empty frame_id";
            tf_rejected_count_.fetch_add(1, std::memory_order_relaxed);
        } else if (is_invalid_frame_id(snap->frame_id) || is_invalid_frame_id(snap->fixed_frame)) {
            snap->tf_ok = false;
            snap->tf_reason = TfFailureReason::InvalidFrameId;
            snap->tf_status = "REJECTED: Invalid frame_id";
            tf_rejected_count_.fetch_add(1, std::memory_order_relaxed);
        } else if (snap->fixed_frame == snap->frame_id) {
            snap->tf_ok = true;
            snap->tf_reason = TfFailureReason::None;
            snap->tf_status = "OK (Same Frame)";
            tf_exact_count_.fetch_add(1, std::memory_order_relaxed);
        } else if (!tf_buffer_) {
            snap->tf_ok = false;
            snap->tf_reason = TfFailureReason::MissingTransform;
            snap->tf_status = "REJECTED: No TF buffer";
            tf_rejected_count_.fetch_add(1, std::memory_order_relaxed);
        } else {
            const auto stamp = rclcpp::Time(slot.msg->header.stamp);
            bool resolved = false;
            std::string exact_err;
            try {
                geometry_msgs::msg::TransformStamped ts;
                if (policy == TransformPolicy::BoundedWait && wait_ms > 0) {
                    ts = tf_buffer_->lookupTransform(
                        snap->fixed_frame, snap->frame_id, stamp,
                        tf2::durationFromSec(double(wait_ms) * 1e-3));
                } else {
                    ts = tf_buffer_->lookupTransform(snap->fixed_frame, snap->frame_id, stamp);
                }
                snap->tf_matrix = transform_to_col_major(ts);
                snap->tf_ok = true;
                snap->tf_fallback_latest = false;
                snap->tf_reason = TfFailureReason::None;
                snap->tf_status = "OK (Exact Stamp)";
                tf_exact_count_.fetch_add(1, std::memory_order_relaxed);
                resolved = true;
            } catch (const tf2::TransformException& ex) {
                exact_err = ex.what();
                snap->tf_reason = classify_tf_exception(exact_err);
            }

            if (!resolved && policy == TransformPolicy::LatestFallback) {
                try {
                    const auto ts = tf_buffer_->lookupTransform(
                        snap->fixed_frame, snap->frame_id, tf2::TimePointZero);
                    snap->tf_matrix = transform_to_col_major(ts);
                    snap->tf_ok = true;
                    snap->tf_fallback_latest = true;
                    snap->tf_reason = TfFailureReason::None;
                    snap->tf_status = "FALLBACK (Latest TF)";
                    tf_fallback_count_.fetch_add(1, std::memory_order_relaxed);
                    resolved = true;
                } catch (const tf2::TransformException& ex2) {
                    exact_err = ex2.what();
                    snap->tf_reason = classify_tf_exception(exact_err);
                }
            }

            if (!resolved) {
                snap->tf_ok = false;
                snap->tf_fallback_latest = false;
                snap->tf_status = std::string("REJECTED (") + to_string(snap->tf_reason) + "): " + exact_err;
                tf_rejected_count_.fetch_add(1, std::memory_order_relaxed);
            }
        }

        const auto tf_end = std::chrono::steady_clock::now();
        snap->tf_end_tp = tf_end;
        snap->tf_lookup_ms = std::chrono::duration<double, std::milli>(tf_end - tf_start).count();
        snap->proc_end_tp = tf_end;

        last_parse_ms_.store(parsed.parse_ms, std::memory_order_relaxed);
        last_tf_lookup_ms_.store(snap->tf_lookup_ms, std::memory_order_relaxed);

        // Epoch fence BEFORE publishing state/snapshot (prevents stale topic or frame leakage).
        if (slot.epoch != subscription_epoch_.load(std::memory_order_acquire) ||
            cur_frame_epoch != frame_epoch_.load(std::memory_order_acquire)) {
            epoch_discarded_count_.fetch_add(1, std::memory_order_relaxed);
            continue;
        }

        bool stale_changed = false;
        std::function<void()> wake_cb;
        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            const bool prev_stale = tf_stale_;
            tf_status_ = snap->tf_status;
            last_tf_reason_ = snap->tf_reason;
            last_path_ = snap->path;
            if (snap->tf_ok) {
                tf_stale_ = false;
                has_valid_tf_ = true;
                last_valid_tf_tp_ = tf_end;
            } else {
                tf_stale_ = has_valid_tf_;
            }
            stale_changed = (prev_stale != tf_stale_);
            wake_cb = on_snapshot_cb_;
        }

        // CRITICAL CORRECTNESS RULE: NEVER publish an invalid-TF snapshot to the render queue!
        // Previous valid snapshot stays intact and UI shows tf_status / stale indicator.
        if (!snap->tf_ok) {
            if (stale_changed && wake_cb) wake_cb();
            continue;
        }

        processed_count_.fetch_add(1, std::memory_order_relaxed);
        bool published = false;
        {
            std::lock_guard<std::mutex> lock(snap_mutex_);
            if (slot.epoch != subscription_epoch_.load(std::memory_order_acquire)) {
                epoch_discarded_count_.fetch_add(1, std::memory_order_relaxed);
                continue;
            }
            if (latest_snap_ && latest_snap_->sequence_id > last_consumed_seq_) {
                snap_replaced_count_.fetch_add(1, std::memory_order_relaxed);
            }
            latest_snap_ = std::move(snap);
            published = true;
        }
        if (published && wake_cb) {
            wake_cb();
        }
    }
}

std::shared_ptr<const ProcessedCloudSnapshot> Ros2Bridge::take_latest_snapshot(uint64_t last_seq) {
    const uint64_t cur_epoch = subscription_epoch_.load(std::memory_order_acquire);
    std::lock_guard<std::mutex> lock(snap_mutex_);
    if (!latest_snap_ || !latest_snap_->tf_ok) return nullptr;
    if (latest_snap_->subscription_epoch != cur_epoch) return nullptr;
    if (latest_snap_->sequence_id <= last_seq) return nullptr;
    last_consumed_seq_ = latest_snap_->sequence_id;
    return latest_snap_;
}

Ros2Stats Ros2Bridge::stats() const {
    Ros2Stats out;
    out.subscription_epoch = subscription_epoch_.load(std::memory_order_acquire);
    const uint64_t rx = received_count_.load(std::memory_order_relaxed);
    const uint64_t bytes = bytes_received_.load(std::memory_order_relaxed);
    out.received_count = rx;
    out.unique_received_count = unique_received_count_.load(std::memory_order_relaxed);
    out.duplicate_stamp_count = duplicate_stamp_count_.load(std::memory_order_relaxed);
    out.accepted_count = accepted_count_.load(std::memory_order_relaxed);
    out.replaced_count = replaced_count_.load(std::memory_order_relaxed);
    out.parse_started_count = parse_started_count_.load(std::memory_order_relaxed);
    out.parse_completed_count = parse_completed_count_.load(std::memory_order_relaxed);
    out.processed_count = processed_count_.load(std::memory_order_relaxed);
    out.snap_replaced_count = snap_replaced_count_.load(std::memory_order_relaxed);
    out.invalid_count = invalid_count_.load(std::memory_order_relaxed);
    out.tf_exact_count = tf_exact_count_.load(std::memory_order_relaxed);
    out.tf_fallback_count = tf_fallback_count_.load(std::memory_order_relaxed);
    out.tf_rejected_count = tf_rejected_count_.load(std::memory_order_relaxed);
    out.epoch_discarded_count = epoch_discarded_count_.load(std::memory_order_relaxed);
    out.bytes_received = bytes;
    out.last_parse_ms = last_parse_ms_.load(std::memory_order_relaxed);
    out.last_tf_lookup_ms = last_tf_lookup_ms_.load(std::memory_order_relaxed);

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
        out.last_tf_reason = last_tf_reason_;
        out.tf_stale = tf_stale_;
        if (tf_stale_ && has_valid_tf_) {
            out.tf_stale_age_ms = std::chrono::duration<double, std::milli>(
                                      std::chrono::steady_clock::now() - last_valid_tf_tp_).count();
        }
        out.last_path = last_path_;
    }
    return out;
}

void Ros2Bridge::reset_stats() {
    received_count_.store(0, std::memory_order_relaxed);
    unique_received_count_.store(0, std::memory_order_relaxed);
    duplicate_stamp_count_.store(0, std::memory_order_relaxed);
    last_rx_stamp_ns_.store(-1, std::memory_order_relaxed);
    accepted_count_.store(0, std::memory_order_relaxed);
    replaced_count_.store(0, std::memory_order_relaxed);
    parse_started_count_.store(0, std::memory_order_relaxed);
    parse_completed_count_.store(0, std::memory_order_relaxed);
    processed_count_.store(0, std::memory_order_relaxed);
    snap_replaced_count_.store(0, std::memory_order_relaxed);
    invalid_count_.store(0, std::memory_order_relaxed);
    tf_exact_count_.store(0, std::memory_order_relaxed);
    tf_fallback_count_.store(0, std::memory_order_relaxed);
    tf_rejected_count_.store(0, std::memory_order_relaxed);
    epoch_discarded_count_.store(0, std::memory_order_relaxed);
    bytes_received_.store(0, std::memory_order_relaxed);
    last_parse_ms_.store(0.0, std::memory_order_relaxed);
    last_tf_lookup_ms_.store(0.0, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(rate_mutex_);
    rate_t0_ = std::chrono::steady_clock::now();
    rate_prev_msgs_ = 0;
    rate_prev_bytes_ = 0;
    cached_hz_ = 0.0;
    cached_mb_s_ = 0.0;
}

} // namespace bamboviz::ros2

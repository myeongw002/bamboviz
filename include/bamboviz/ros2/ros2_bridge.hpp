#pragma once

#include <bamboviz/profiling/profiler.hpp>
#include <bamboviz/render/scene_renderer.hpp>
#include <bamboviz/ros2/pointcloud2_parser.hpp>

#include <rclcpp/rclcpp.hpp>
#include <sensor_msgs/msg/point_cloud2.hpp>
#include <tf2_ros/buffer.h>
#include <tf2_ros/transform_listener.h>

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace bamboviz::ros2 {

enum class QosPreset : uint8_t {
    Auto = 0,
    SensorData = 1,
    ReliableVolatile = 2,
    ReliableTransientLocal = 3,
    BestEffortVolatile = 4,
};

enum class TransformPolicy : uint8_t {
    ExactTimestamp = 0,  // Default: require TF at exact message stamp; reject otherwise
    BoundedWait = 1,     // Wait up to wait_ms on Worker Thread only, then reject
    LatestFallback = 2,  // Explicit opt-in: fall back to latest TF and flag in UI
    RejectInvalid = 3,   // Strict reject of any missing/invalid/extrapolated TF
};

enum class TfFailureReason : uint8_t {
    None = 0,
    MissingTransform = 1,
    ExtrapolationPast = 2,
    ExtrapolationFuture = 3,
    InvalidFrameId = 4,
    EmptyFrameId = 5,
    LookupException = 6,
};

[[nodiscard]] const char* to_string(QosPreset preset);
[[nodiscard]] const char* to_string(TransformPolicy policy);
[[nodiscard]] const char* to_string(TfFailureReason reason);

struct TopicEntry {
    std::string name{};
    std::string type{};
    size_t publisher_count = 0;
    size_t subscriber_count = 0;
    std::string qos_summary{};
    bool compatible = true;
    bool is_pointcloud2 = false;
};

struct ProcessedCloudSnapshot {
    uint64_t sequence_id = 0;
    uint64_t subscription_epoch = 0;
    int64_t msg_stamp_ns = 0;       // ROS Clock domain (header.stamp)
    std::string source_topic{};
    std::string frame_id{};
    std::string fixed_frame{};

    // Monotonic steady_clock domain (same host CLOCK_MONOTONIC)
    std::chrono::steady_clock::time_point callback_tp{};     // T4
    std::chrono::steady_clock::time_point proc_start_tp{};   // T5
    std::chrono::steady_clock::time_point parse_end_tp{};    // T6
    std::chrono::steady_clock::time_point tf_end_tp{};       // T7
    std::chrono::steady_clock::time_point proc_end_tp{};     // T8 (snapshot ready)

    double parse_ms = 0.0;
    double tf_lookup_ms = 0.0;
    ParsePath path = ParsePath::None;
    GpuPointLayoutDesc layout{};

    // Either holds owned msg shared_ptr (Direct Path) or repacked buffer (Generic Path).
    sensor_msgs::msg::PointCloud2::ConstSharedPtr raw_msg{};
    std::vector<uint8_t> repacked{};
    std::span<const uint8_t> gpu_bytes{};

    std::array<float, 16> tf_matrix{
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1,
    };
    bool tf_ok = false;
    bool tf_fallback_latest = false;
    TfFailureReason tf_reason = TfFailureReason::None;
    std::string tf_status{"UNRESOLVED"};
};

struct Ros2Stats {
    uint64_t subscription_epoch = 0;
    uint64_t received_count = 0;
    uint64_t unique_received_count = 0;
    uint64_t duplicate_stamp_count = 0;
    uint64_t accepted_count = 0;
    uint64_t replaced_count = 0;
    uint64_t parse_started_count = 0;
    uint64_t parse_completed_count = 0;
    uint64_t processed_count = 0;
    uint64_t snap_replaced_count = 0;
    uint64_t invalid_count = 0;
    uint64_t tf_exact_count = 0;
    uint64_t tf_fallback_count = 0;
    uint64_t tf_rejected_count = 0;
    uint64_t epoch_discarded_count = 0;
    uint64_t bytes_received = 0;
    double input_hz = 0.0;
    double bandwidth_mb_s = 0.0;
    double last_parse_ms = 0.0;
    double last_tf_lookup_ms = 0.0;
    bool tf_stale = false;
    double tf_stale_age_ms = 0.0;
    TfFailureReason last_tf_reason = TfFailureReason::None;
    std::string qos_warning{};
    std::string active_topic{};
    std::string last_error{};
    std::string tf_status{"N/A"};
    ParsePath last_path = ParsePath::None;
};

// Manages a dedicated ROS2 executor thread, worker processing thread, Latest-Frame slot,
// topic discovery, QoS matching, subscription epoch fencing, and tf2 transform buffer.
class Ros2Bridge {
public:
    Ros2Bridge() = default;
    ~Ros2Bridge();

    Ros2Bridge(const Ros2Bridge&) = delete;
    Ros2Bridge& operator=(const Ros2Bridge&) = delete;

    bool init(const std::string& node_name = "bamboviz_node",
              std::string* error = nullptr);
    void shutdown();

    [[nodiscard]] bool active() const { return running_.load(std::memory_order_acquire); }

    std::vector<TopicEntry> discover_topics(bool only_pointcloud2 = false);
    std::vector<std::string> discover_frames();

    bool subscribe_pointcloud(const std::string& topic, QosPreset qos = QosPreset::Auto,
                              uint32_t depth = 5, std::string* error = nullptr);
    void unsubscribe();

    void set_fixed_frame(const std::string& frame);
    [[nodiscard]] std::string fixed_frame() const;

    void set_transform_policy(TransformPolicy policy, uint32_t bounded_wait_ms = 10);
    [[nodiscard]] TransformPolicy transform_policy() const;

    // Optional wake-up callback fired on the Worker Thread (outside internal mutexes)
    // whenever a new valid snapshot is published or TF stale state changes.
    void set_on_snapshot_callback(std::function<void()> cb);

    // Optional ablation toggles for Phase 3.5-C measurements (all true by default).
    void set_enable_parsing(bool v) { enable_parsing_.store(v, std::memory_order_release); }
    void set_enable_tf_lookup(bool v) { enable_tf_lookup_.store(v, std::memory_order_release); }

    [[nodiscard]] uint64_t subscription_epoch() const {
        return subscription_epoch_.load(std::memory_order_acquire);
    }

    // Direct access to internal tf_buffer_ for deterministic unit tests (e.g. injecting TF / checking).
    [[nodiscard]] std::shared_ptr<tf2_ros::Buffer> tf_buffer() const { return tf_buffer_; }
    [[nodiscard]] std::shared_ptr<rclcpp::Node> node() const { return node_; }

    // Non-blocking: returns the latest VALID processed snapshot if newer than `last_seq`
    // and matching the current subscription epoch.
    [[nodiscard]] std::shared_ptr<const ProcessedCloudSnapshot> take_latest_snapshot(uint64_t last_seq);

    [[nodiscard]] Ros2Stats stats() const;
    void reset_stats();

private:
    void executor_loop();
    void worker_loop();
    void on_pointcloud_msg(sensor_msgs::msg::PointCloud2::ConstSharedPtr msg, uint64_t cb_epoch,
                           std::string cb_topic);
    rclcpp::QoS resolve_qos(const std::string& topic, QosPreset preset, uint32_t depth,
                            std::string& summary_out, bool& compat_out);

    std::atomic<bool> running_{false};
    std::atomic<bool> stop_worker_{false};
    std::atomic<bool> enable_parsing_{true};
    std::atomic<bool> enable_tf_lookup_{true};
    bool owns_rclcpp_init_ = false;

    std::shared_ptr<rclcpp::Node> node_{};
    std::shared_ptr<rclcpp::executors::SingleThreadedExecutor> executor_{};
    std::shared_ptr<tf2_ros::Buffer> tf_buffer_{};
    std::shared_ptr<tf2_ros::TransformListener> tf_listener_{};
    rclcpp::Subscription<sensor_msgs::msg::PointCloud2>::SharedPtr sub_{};

    std::thread exec_thread_{};
    std::thread worker_thread_{};

    // Subscription epoch incremented on subscribe/unsubscribe (guards old sub callbacks).
    // Frame epoch incremented on set_fixed_frame (invalidates in-flight worker work without killing sub callback).
    std::atomic<uint64_t> subscription_epoch_{0};
    std::atomic<uint64_t> frame_epoch_{0};
    std::atomic<uint8_t> tf_policy_{static_cast<uint8_t>(TransformPolicy::ExactTimestamp)};
    std::atomic<uint32_t> tf_wait_ms_{10};

    // Latest raw message overwrite slot (Callback -> Worker)
    struct RawSlot {
        sensor_msgs::msg::PointCloud2::ConstSharedPtr msg{};
        std::chrono::steady_clock::time_point callback_tp{};
        uint64_t seq = 0;
        uint64_t epoch = 0;
        std::string source_topic{};
    };
    mutable std::mutex raw_mutex_{};
    std::condition_variable raw_cv_{};
    RawSlot raw_slot_{};
    bool raw_has_new_ = false;

    // Latest valid processed snapshot (Worker -> Main/Render Thread)
    mutable std::mutex snap_mutex_{};
    std::shared_ptr<const ProcessedCloudSnapshot> latest_snap_{};
    uint64_t last_consumed_seq_ = 0;

    // Fixed frame & status
    mutable std::mutex state_mutex_{};
    std::string fixed_frame_{"map"};
    std::string active_topic_{};
    std::string qos_warning_{};
    std::string last_error_{};
    std::string tf_status_{"N/A"};
    TfFailureReason last_tf_reason_ = TfFailureReason::None;
    bool tf_stale_ = false;
    std::chrono::steady_clock::time_point last_valid_tf_tp_{};
    bool has_valid_tf_ = false;
    ParsePath last_path_ = ParsePath::None;
    std::function<void()> on_snapshot_cb_{};

    // Counters
    std::atomic<uint64_t> received_count_{0};
    std::atomic<uint64_t> unique_received_count_{0};
    std::atomic<uint64_t> duplicate_stamp_count_{0};
    std::atomic<int64_t> last_rx_stamp_ns_{-1};
    std::atomic<uint64_t> accepted_count_{0};
    std::atomic<uint64_t> replaced_count_{0};
    std::atomic<uint64_t> parse_started_count_{0};
    std::atomic<uint64_t> parse_completed_count_{0};
    std::atomic<uint64_t> processed_count_{0};
    std::atomic<uint64_t> snap_replaced_count_{0};
    std::atomic<uint64_t> invalid_count_{0};
    std::atomic<uint64_t> tf_exact_count_{0};
    std::atomic<uint64_t> tf_fallback_count_{0};
    std::atomic<uint64_t> tf_rejected_count_{0};
    std::atomic<uint64_t> epoch_discarded_count_{0};
    std::atomic<uint64_t> bytes_received_{0};
    std::atomic<uint64_t> seq_gen_{0};
    std::atomic<double> last_parse_ms_{0.0};
    std::atomic<double> last_tf_lookup_ms_{0.0};

    // Rolling rate calculation
    mutable std::mutex rate_mutex_{};
    mutable std::chrono::steady_clock::time_point rate_t0_{};
    mutable uint64_t rate_prev_msgs_ = 0;
    mutable uint64_t rate_prev_bytes_ = 0;
    mutable double cached_hz_ = 0.0;
    mutable double cached_mb_s_ = 0.0;
};

} // namespace bamboviz::ros2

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

[[nodiscard]] const char* to_string(QosPreset preset);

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
    int64_t msg_stamp_ns = 0;       // ROS Clock domain
    std::string frame_id{};
    std::chrono::steady_clock::time_point callback_tp{}; // Steady Clock domain
    std::chrono::steady_clock::time_point proc_start_tp{};
    std::chrono::steady_clock::time_point proc_end_tp{};
    double parse_ms = 0.0;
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
    bool tf_ok = true;
    bool tf_fallback_latest = false;
    std::string tf_status{"OK (identity)"};
};

struct Ros2Stats {
    uint64_t received_count = 0;
    uint64_t processed_count = 0;
    uint64_t replaced_count = 0;
    uint64_t invalid_count = 0;
    uint64_t tf_rejected_count = 0;
    uint64_t bytes_received = 0;
    double input_hz = 0.0;
    double bandwidth_mb_s = 0.0;
    double last_parse_ms = 0.0;
    std::string qos_warning{};
    std::string active_topic{};
    std::string last_error{};
    std::string tf_status{"N/A"};
    ParsePath last_path = ParsePath::None;
};

// Manages a dedicated ROS2 executor thread, worker processing thread, Latest-Frame slot,
// topic discovery, QoS matching, and tf2 transform buffer. Completely decoupled from Dawn/BamboUI.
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

    // Non-blocking: returns the latest processed snapshot if newer than `last_seq`.
    [[nodiscard]] std::shared_ptr<const ProcessedCloudSnapshot> take_latest_snapshot(uint64_t last_seq);

    [[nodiscard]] Ros2Stats stats() const;
    void reset_stats();

private:
    void executor_loop();
    void worker_loop();
    void on_pointcloud_msg(sensor_msgs::msg::PointCloud2::ConstSharedPtr msg);
    rclcpp::QoS resolve_qos(const std::string& topic, QosPreset preset, uint32_t depth, std::string& summary_out, bool& compat_out);

    std::atomic<bool> running_{false};
    std::atomic<bool> stop_worker_{false};
    bool owns_rclcpp_init_ = false;

    std::shared_ptr<rclcpp::Node> node_{};
    std::shared_ptr<rclcpp::executors::SingleThreadedExecutor> executor_{};
    std::shared_ptr<tf2_ros::Buffer> tf_buffer_{};
    std::shared_ptr<tf2_ros::TransformListener> tf_listener_{};
    rclcpp::Subscription<sensor_msgs::msg::PointCloud2>::SharedPtr sub_{};

    std::thread exec_thread_{};
    std::thread worker_thread_{};

    // Latest raw message overwrite slot (Callback -> Worker)
    struct RawSlot {
        sensor_msgs::msg::PointCloud2::ConstSharedPtr msg{};
        std::chrono::steady_clock::time_point callback_tp{};
        uint64_t seq = 0;
    };
    mutable std::mutex raw_mutex_{};
    std::condition_variable raw_cv_{};
    RawSlot raw_slot_{};
    bool raw_has_new_ = false;

    // Latest processed snapshot (Worker -> Main/Render Thread)
    mutable std::mutex snap_mutex_{};
    std::shared_ptr<const ProcessedCloudSnapshot> latest_snap_{};

    // Fixed frame & stats
    mutable std::mutex state_mutex_{};
    std::string fixed_frame_{"map"};
    std::string active_topic_{};
    std::string qos_warning_{};
    std::string last_error_{};
    std::string tf_status_{"N/A"};
    ParsePath last_path_ = ParsePath::None;

    std::atomic<uint64_t> received_count_{0};
    std::atomic<uint64_t> processed_count_{0};
    std::atomic<uint64_t> replaced_count_{0};
    std::atomic<uint64_t> invalid_count_{0};
    std::atomic<uint64_t> tf_rejected_count_{0};
    std::atomic<uint64_t> bytes_received_{0};
    std::atomic<uint64_t> seq_gen_{0};
    std::atomic<double> last_parse_ms_{0.0};

    // Rolling rate calculation
    mutable std::mutex rate_mutex_{};
    mutable std::chrono::steady_clock::time_point rate_t0_{};
    mutable uint64_t rate_prev_msgs_ = 0;
    mutable uint64_t rate_prev_bytes_ = 0;
    mutable double cached_hz_ = 0.0;
    mutable double cached_mb_s_ = 0.0;
};

} // namespace bamboviz::ros2

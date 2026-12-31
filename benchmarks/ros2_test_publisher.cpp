#include <bamboviz/profiling/pipeline_tracker.hpp>
#include <bamboviz/scene/point_cloud.hpp>

#include <geometry_msgs/msg/transform_stamped.hpp>
#include <rclcpp/rclcpp.hpp>
#include <sensor_msgs/msg/point_cloud2.hpp>
#include <tf2_ros/static_transform_broadcaster.h>
#include <tf2_ros/transform_broadcaster.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace {

void init_xyzi_header(sensor_msgs::msg::PointCloud2& msg, uint32_t count,
                      const std::string& frame_id) {
    msg.header.frame_id = frame_id;
    msg.height = 1;
    msg.width = count;
    msg.is_bigendian = false;
    msg.is_dense = true;
    msg.point_step = 16;
    msg.row_step = count * 16u;
    msg.fields.clear();

    auto add_field = [&](const std::string& name, uint32_t offset, uint8_t dt) {
        sensor_msgs::msg::PointField f;
        f.name = name;
        f.offset = offset;
        f.datatype = dt;
        f.count = 1;
        msg.fields.push_back(f);
    };
    add_field("x", 0, sensor_msgs::msg::PointField::FLOAT32);
    add_field("y", 4, sensor_msgs::msg::PointField::FLOAT32);
    add_field("z", 8, sensor_msgs::msg::PointField::FLOAT32);
    add_field("intensity", 12, sensor_msgs::msg::PointField::FLOAT32);
}

bool load_kitti_bin(const std::string& path, std::vector<uint8_t>& out, uint32_t& out_count) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const auto sz = in.tellg();
    if (sz <= 0 || (sz % 16) != 0) return false;
    in.seekg(0);
    out.resize(size_t(sz));
    in.read(reinterpret_cast<char*>(out.data()), sz);
    out_count = uint32_t(sz / 16);
    return true;
}

// Writes a high-contrast beacon cluster in the last 64 points encoding seq % 8 in Z/intensity
// so external screen capture can verify visual frame transitions (clean-room freshness check).
void write_visual_beacon(uint8_t* data, uint32_t count, uint64_t seq) {
    if (count < 64) return;
    const uint32_t base = count - 64;
    const float phase = float(seq % 8u);
    const float cx = -8.0f + phase * 2.2f;
    const float cy = 0.0f;
    const float cz = 4.0f;
    const float inten = (seq % 2u == 0) ? 1.0f : 0.05f;
    for (uint32_t i = 0; i < 64; ++i) {
        float x = cx + float(int(i % 8) - 4) * 0.12f;
        float y = cy + float(int(i / 8) - 4) * 0.12f;
        float z = cz;
        size_t off = size_t(base + i) * 16u;
        std::memcpy(data + off + 0, &x, 4);
        std::memcpy(data + off + 4, &y, 4);
        std::memcpy(data + off + 8, &z, 4);
        std::memcpy(data + off + 12, &inten, 4);
    }
}

} // namespace

int main(int argc, char** argv) {
    rclcpp::init(argc, argv);

    std::string topic = "/points_raw";
    std::string frame_id = "lidar_link";
    std::string fixed_frame = "map";
    std::string kitti_bin;
    std::string mode = "preallocated"; // legacy | preallocated | reusable | mutated
    std::string pub_log_path;
    uint32_t point_count = 1'000'000;
    double rate_hz = 10.0;
    bool best_effort = true;
    bool transient_local = false;
    bool once = false;
    bool publish_tf = true;
    bool dynamic_tf = true;
    bool visual_beacon = false;
    double duration_s = 0.0; // 0 = run forever

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--topic" && i + 1 < argc) topic = argv[++i];
        else if (arg == "--points" && i + 1 < argc) point_count = std::stoul(argv[++i]);
        else if (arg == "--rate" && i + 1 < argc) rate_hz = std::stod(argv[++i]);
        else if (arg == "--frame" && i + 1 < argc) frame_id = argv[++i];
        else if (arg == "--fixed-frame" && i + 1 < argc) fixed_frame = argv[++i];
        else if (arg == "--kitti-bin" && i + 1 < argc) kitti_bin = argv[++i];
        else if (arg == "--mode" && i + 1 < argc) mode = argv[++i];
        else if (arg == "--pub-log" && i + 1 < argc) pub_log_path = argv[++i];
        else if (arg == "--reliable") best_effort = false;
        else if (arg == "--transient-local") { transient_local = true; best_effort = false; }
        else if (arg == "--once") { once = true; transient_local = true; best_effort = false; }
        else if (arg == "--no-tf") publish_tf = false;
        else if (arg == "--static-tf") dynamic_tf = false;
        else if (arg == "--visual-beacon") visual_beacon = true;
        else if (arg == "--duration" && i + 1 < argc) duration_s = std::stod(argv[++i]);
    }

    auto node = std::make_shared<rclcpp::Node>("bamboviz_test_publisher");
    rclcpp::QoS qos(5);
    if (best_effort) qos.best_effort();
    else qos.reliable();
    if (transient_local) qos.transient_local();
    else qos.durability_volatile();
    auto pub = node->create_publisher<sensor_msgs::msg::PointCloud2>(topic, qos);

    std::shared_ptr<tf2_ros::TransformBroadcaster> tf_br;
    std::shared_ptr<tf2_ros::StaticTransformBroadcaster> stf_br;
    if (publish_tf) {
        if (dynamic_tf) tf_br = std::make_shared<tf2_ros::TransformBroadcaster>(node);
        else stf_br = std::make_shared<tf2_ros::StaticTransformBroadcaster>(node);
    }

    std::vector<uint8_t> raw_bytes;
    uint32_t actual_count = 0;
    const auto gen_t0 = std::chrono::steady_clock::now();
    if (!kitti_bin.empty() && load_kitti_bin(kitti_bin, raw_bytes, actual_count)) {
        std::printf("[pub] Loaded KITTI bin: %s (%u points)\n", kitti_bin.c_str(), actual_count);
    } else {
        auto cloud = bamboviz::SyntheticPointCloudGenerator::generate(
            point_count, bamboviz::PointLayout::XYZI, bamboviz::PointDistribution::LiDARRadial, 42u);
        raw_bytes = std::move(cloud.bytes);
        actual_count = cloud.point_count;
        std::printf("[pub] Generated synthetic LiDAR cloud: %u points\n", actual_count);
    }
    const double gen_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - gen_t0).count();

    std::ofstream pub_log;
    if (!pub_log_path.empty()) {
        pub_log.open(pub_log_path);
        pub_log << "pub_seq,ros_stamp_ns,t1_ready_ns,t2_begin_ns,t3_ret_ns,pub_call_ms,bytes,deadline_miss\n";
    }

    auto send_tf = [&](const rclcpp::Time& stamp, double t) {
        if (!publish_tf) return;
        geometry_msgs::msg::TransformStamped ts;
        ts.header.stamp = stamp;
        ts.header.frame_id = fixed_frame;
        ts.child_frame_id = frame_id;
        if (dynamic_tf) {
            ts.transform.translation.x = 2.0 * std::sin(t * 0.5);
            ts.transform.translation.y = 2.0 * std::cos(t * 0.5) - 2.0;
            ts.transform.translation.z = 0.0;
            const double yaw = 0.25 * std::sin(t * 0.3);
            ts.transform.rotation.z = std::sin(yaw * 0.5);
            ts.transform.rotation.w = std::cos(yaw * 0.5);
            tf_br->sendTransform(ts);
        } else {
            ts.transform.rotation.w = 1.0;
            stf_br->sendTransform(ts);
        }
    };

    // Preallocated message buffer for non-legacy modes (zero 16-32 MB realloc/copy per frame).
    sensor_msgs::msg::PointCloud2 reusable_msg;
    init_xyzi_header(reusable_msg, actual_count, frame_id);
    if (mode != "legacy") {
        reusable_msg.data = raw_bytes;
    }

    const double period_s = rate_hz > 0.0 ? (1.0 / rate_hz) : 1.0;
    std::printf("[pub] mode=%s gen=%.2fms topic=%s pts=%u rate=%.1fHz QoS=%s/%s TF=%s once=%d beacon=%d\n",
                mode.c_str(), gen_ms, topic.c_str(), actual_count, rate_hz,
                best_effort ? "BestEffort" : "Reliable",
                transient_local ? "TransientLocal" : "Volatile",
                publish_tf ? (dynamic_tf ? "Dynamic" : "Static") : "OFF",
                int(once), int(visual_beacon));
    std::fflush(stdout);

    if (!dynamic_tf && publish_tf) send_tf(node->now(), 0.0);

    const auto start_tp = std::chrono::steady_clock::now();
    uint64_t seq = 0;
    uint64_t deadline_misses = 0;
    double sum_pub_ms = 0.0;
    double max_pub_ms = 0.0;

    if (once) {
        const auto ros_now = node->now();
        reusable_msg.header.stamp = ros_now;
        if (visual_beacon) write_visual_beacon(reusable_msg.data.data(), actual_count, 0);
        if (dynamic_tf && publish_tf) send_tf(ros_now, 0.0);
        const int64_t t1 = bamboviz::PipelineTracker::steady_now_ns();
        const int64_t t2 = bamboviz::PipelineTracker::steady_now_ns();
        pub->publish(reusable_msg);
        const int64_t t3 = bamboviz::PipelineTracker::steady_now_ns();
        seq = 1;
        sum_pub_ms = double(t3 - t2) * 1e-6;
        max_pub_ms = sum_pub_ms;
        if (pub_log) {
            pub_log << "1," << ros_now.nanoseconds() << "," << t1 << "," << t2 << "," << t3 << ","
                    << sum_pub_ms << "," << reusable_msg.data.size() << ",0\n";
            pub_log.flush();
        }
        // Stay alive so latched TransientLocal delivers to late-joining subscribers.
        while (rclcpp::ok()) {
            const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start_tp).count();
            if (duration_s > 0.0 && elapsed >= duration_s) break;
            rclcpp::spin_some(node);
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    } else {
        while (rclcpp::ok()) {
            const auto now_s = std::chrono::steady_clock::now();
            const double elapsed = std::chrono::duration<double>(now_s - start_tp).count();
            if (duration_s > 0.0 && elapsed >= duration_s) break;

            const auto ros_now = node->now();
            if (dynamic_tf && publish_tf) send_tf(ros_now, elapsed);

            const int64_t t1 = bamboviz::PipelineTracker::steady_now_ns();
            int64_t t2 = 0, t3 = 0;
            uint64_t bytes = 0;

            if (mode == "legacy") {
                sensor_msgs::msg::PointCloud2 msg;
                init_xyzi_header(msg, actual_count, frame_id);
                msg.header.stamp = ros_now;
                msg.data.assign(raw_bytes.begin(), raw_bytes.end());
                if (visual_beacon) write_visual_beacon(msg.data.data(), actual_count, seq);
                bytes = msg.data.size();
                t2 = bamboviz::PipelineTracker::steady_now_ns();
                pub->publish(msg);
                t3 = bamboviz::PipelineTracker::steady_now_ns();
            } else {
                reusable_msg.header.stamp = ros_now;
                if (mode == "mutated") {
                    const float shift = 0.25f * std::sin(float(seq) * 0.1f);
                    float* fptr = reinterpret_cast<float*>(reusable_msg.data.data());
                    for (uint32_t i = 0; i < actual_count; i += 64) {
                        fptr[size_t(i) * 4 + 2] += shift * 0.01f;
                    }
                }
                if (visual_beacon) write_visual_beacon(reusable_msg.data.data(), actual_count, seq);
                bytes = reusable_msg.data.size();
                t2 = bamboviz::PipelineTracker::steady_now_ns();
                pub->publish(reusable_msg);
                t3 = bamboviz::PipelineTracker::steady_now_ns();
            }

            const double pub_ms = double(t3 - t2) * 1e-6;
            sum_pub_ms += pub_ms;
            if (pub_ms > max_pub_ms) max_pub_ms = pub_ms;
            ++seq;

            rclcpp::spin_some(node);
            const auto wake = start_tp + std::chrono::microseconds(int64_t(double(seq) * period_s * 1e6));
            const bool miss = (std::chrono::steady_clock::now() > wake);
            if (miss) ++deadline_misses;

            if (pub_log) {
                pub_log << seq << "," << ros_now.nanoseconds() << "," << t1 << "," << t2 << "," << t3 << ","
                        << pub_ms << "," << bytes << "," << int(miss) << "\n";
            }

            if (!miss) std::this_thread::sleep_until(wake);
        }
    }

    const double total_s = std::max(1e-6, std::chrono::duration<double>(std::chrono::steady_clock::now() - start_tp).count());
    std::printf("[pub] Done. published=%llu actual_hz=%.2f avg_pub_ms=%.3f max_pub_ms=%.3f deadline_miss=%llu\n",
                static_cast<unsigned long long>(seq),
                double(seq) / total_s,
                seq > 0 ? sum_pub_ms / double(seq) : 0.0,
                max_pub_ms,
                static_cast<unsigned long long>(deadline_misses));
    std::fflush(stdout);
    rclcpp::shutdown();
    return 0;
}

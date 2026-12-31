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

sensor_msgs::msg::PointCloud2 make_xyzi_msg(const uint8_t* data, uint32_t count,
                                            const std::string& frame_id,
                                            const rclcpp::Time& stamp) {
    sensor_msgs::msg::PointCloud2 msg;
    msg.header.stamp = stamp;
    msg.header.frame_id = frame_id;
    msg.height = 1;
    msg.width = count;
    msg.is_bigendian = false;
    msg.is_dense = true;
    msg.point_step = 16;
    msg.row_step = count * 16u;

    auto add_field = [&](const std::string& name, uint32_t offset) {
        sensor_msgs::msg::PointField f;
        f.name = name;
        f.offset = offset;
        f.datatype = sensor_msgs::msg::PointField::FLOAT32;
        f.count = 1;
        msg.fields.push_back(f);
    };
    add_field("x", 0);
    add_field("y", 4);
    add_field("z", 8);
    add_field("intensity", 12);

    msg.data.assign(data, data + size_t(count) * 16u);
    return msg;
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

} // namespace

int main(int argc, char** argv) {
    rclcpp::init(argc, argv);

    std::string topic = "/points_raw";
    std::string frame_id = "lidar_link";
    std::string fixed_frame = "map";
    std::string kitti_bin;
    uint32_t point_count = 1'000'000;
    double rate_hz = 10.0;
    bool best_effort = true;
    bool publish_tf = true;
    bool dynamic_tf = true;
    double duration_s = 0.0; // 0 = run forever

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--topic" && i + 1 < argc) topic = argv[++i];
        else if (arg == "--points" && i + 1 < argc) point_count = std::stoul(argv[++i]);
        else if (arg == "--rate" && i + 1 < argc) rate_hz = std::stod(argv[++i]);
        else if (arg == "--frame" && i + 1 < argc) frame_id = argv[++i];
        else if (arg == "--fixed-frame" && i + 1 < argc) fixed_frame = argv[++i];
        else if (arg == "--kitti-bin" && i + 1 < argc) kitti_bin = argv[++i];
        else if (arg == "--reliable") best_effort = false;
        else if (arg == "--no-tf") publish_tf = false;
        else if (arg == "--static-tf") dynamic_tf = false;
        else if (arg == "--duration" && i + 1 < argc) duration_s = std::stod(argv[++i]);
    }

    auto node = std::make_shared<rclcpp::Node>("bamboviz_test_publisher");
    rclcpp::QoS qos(5);
    if (best_effort) qos.best_effort().durability_volatile();
    else qos.reliable().durability_volatile();
    auto pub = node->create_publisher<sensor_msgs::msg::PointCloud2>(topic, qos);

    std::shared_ptr<tf2_ros::TransformBroadcaster> tf_br;
    std::shared_ptr<tf2_ros::StaticTransformBroadcaster> stf_br;
    if (publish_tf) {
        if (dynamic_tf) tf_br = std::make_shared<tf2_ros::TransformBroadcaster>(node);
        else stf_br = std::make_shared<tf2_ros::StaticTransformBroadcaster>(node);
    }

    std::vector<uint8_t> raw_bytes;
    uint32_t actual_count = 0;
    if (!kitti_bin.empty() && load_kitti_bin(kitti_bin, raw_bytes, actual_count)) {
        std::printf("[pub] Loaded KITTI bin: %s (%u points)\n", kitti_bin.c_str(), actual_count);
    } else {
        auto cloud = bamboviz::SyntheticPointCloudGenerator::generate(
            point_count, bamboviz::PointLayout::XYZI, bamboviz::PointDistribution::LiDARRadial, 42u);
        raw_bytes = std::move(cloud.bytes);
        actual_count = cloud.point_count;
        std::printf("[pub] Generated synthetic LiDAR cloud: %u points\n", actual_count);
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

    const auto start_tp = std::chrono::steady_clock::now();
    const double period_s = rate_hz > 0.0 ? (1.0 / rate_hz) : 1.0;
    std::printf("[pub] Publishing %s (%u pts, %.1f Hz, QoS=%s, TF=%s)\n",
                topic.c_str(), actual_count, rate_hz,
                best_effort ? "BestEffort" : "Reliable",
                publish_tf ? (dynamic_tf ? "Dynamic" : "Static") : "OFF");
    std::fflush(stdout);

    if (!dynamic_tf && publish_tf) send_tf(node->now(), 0.0);

    uint64_t seq = 0;
    while (rclcpp::ok()) {
        const auto now_s = std::chrono::steady_clock::now();
        const double elapsed = std::chrono::duration<double>(now_s - start_tp).count();
        if (duration_s > 0.0 && elapsed >= duration_s) break;

        const auto ros_now = node->now();
        if (dynamic_tf && publish_tf) send_tf(ros_now, elapsed);
        auto msg = make_xyzi_msg(raw_bytes.data(), actual_count, frame_id, ros_now);
        pub->publish(msg);
        ++seq;

        rclcpp::spin_some(node);
        const auto wake = start_tp + std::chrono::microseconds(int64_t(double(seq) * period_s * 1e6));
        std::this_thread::sleep_until(wake);
    }

    std::printf("[pub] Done. Published %llu messages.\n", static_cast<unsigned long long>(seq));
    rclcpp::shutdown();
    return 0;
}

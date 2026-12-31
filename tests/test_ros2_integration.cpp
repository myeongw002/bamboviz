#include <bamboviz/ros2/ros2_bridge.hpp>

#include <geometry_msgs/msg/transform_stamped.hpp>
#include <rclcpp/rclcpp.hpp>
#include <sensor_msgs/msg/point_cloud2.hpp>
#include <tf2_ros/static_transform_broadcaster.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>

namespace {
int g_failures = 0;
void check(bool cond, const char* name, const std::string& detail = {}) {
    if (cond) std::printf("[PASS] %s%s%s\n", name, detail.empty() ? "" : " — ", detail.c_str());
    else { ++g_failures; std::printf("[FAIL] %s%s%s\n", name, detail.empty() ? "" : " — ", detail.c_str()); }
}
} // namespace

int main() {
    bamboviz::ros2::Ros2Bridge bridge;
    std::string err;
    check(bridge.init("test_bamboviz_bridge", &err), "Ros2Bridge init", err);
    bridge.set_fixed_frame("map");

    // Local test publisher node
    auto pub_node = std::make_shared<rclcpp::Node>("test_pc2_pub");
    auto pub = pub_node->create_publisher<sensor_msgs::msg::PointCloud2>(
        "/test_points_bamboviz", rclcpp::SensorDataQoS());
    auto stf = std::make_shared<tf2_ros::StaticTransformBroadcaster>(pub_node);

    geometry_msgs::msg::TransformStamped tf_msg;
    tf_msg.header.stamp = pub_node->now();
    tf_msg.header.frame_id = "map";
    tf_msg.child_frame_id = "sensor_link";
    tf_msg.transform.translation.x = 5.0;
    tf_msg.transform.translation.y = -2.0;
    tf_msg.transform.translation.z = 1.5;
    tf_msg.transform.rotation.w = 1.0;
    stf->sendTransform(tf_msg);

    // Wait briefly for discovery
    std::this_thread::sleep_for(std::chrono::milliseconds(400));
    rclcpp::spin_some(pub_node);

    auto topics = bridge.discover_topics(true);
    bool found = false;
    for (const auto& t : topics) {
        if (t.name == "/test_points_bamboviz") found = true;
    }
    check(found, "Topic discovery finds PointCloud2 topic");

    // QoS mismatch test: pub is BestEffort, sub asks Reliable
    bridge.subscribe_pointcloud("/test_points_bamboviz", bamboviz::ros2::QosPreset::ReliableVolatile, 5);
    auto st_mis = bridge.stats();
    check(!st_mis.qos_warning.empty(), "QoS incompatibility detected", st_mis.qos_warning);

    // Subscribe with Auto QoS
    check(bridge.subscribe_pointcloud("/test_points_bamboviz", bamboviz::ros2::QosPreset::Auto, 5),
          "Subscribe with Auto QoS");

    sensor_msgs::msg::PointCloud2 pc;
    pc.header.frame_id = "sensor_link";
    pc.height = 1; pc.width = 4; pc.point_step = 16; pc.row_step = 64;
    pc.is_dense = true;
    for (auto [n, o] : std::initializer_list<std::pair<const char*, uint32_t>>{{"x",0},{"y",4},{"z",8},{"intensity",12}}) {
        sensor_msgs::msg::PointField f; f.name = n; f.offset = o; f.datatype = sensor_msgs::msg::PointField::FLOAT32; f.count = 1;
        pc.fields.push_back(f);
    }
    pc.data.resize(64, 0);
    for (uint32_t i = 0; i < 4; ++i) {
        float v = float(i);
        std::memcpy(pc.data.data() + i * 16, &v, 4);
    }

    // Publish several frames
    std::shared_ptr<const bamboviz::ros2::ProcessedCloudSnapshot> snap;
    for (int k = 0; k < 20; ++k) {
        pc.header.stamp = pub_node->now();
        pub->publish(pc);
        rclcpp::spin_some(pub_node);
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        snap = bridge.take_latest_snapshot(0);
        if (snap && snap->tf_ok) break;
    }

    check(snap != nullptr, "Received & processed PointCloud2 snapshot");
    if (snap) {
        check(snap->path == bamboviz::ros2::ParsePath::Direct, "Snapshot used Direct Path");
        check(snap->tf_ok, "TF2 lookup succeeded", snap->tf_status);
        // Column-major translation lives at indices 12, 13, 14
        check(std::fabs(snap->tf_matrix[12] - 5.0f) < 1e-4f &&
              std::fabs(snap->tf_matrix[13] + 2.0f) < 1e-4f &&
              std::fabs(snap->tf_matrix[14] - 1.5f) < 1e-4f,
              "TF2 matrix translation exact (5.0, -2.0, 1.5)");
    }

    // Malformed message must not crash
    sensor_msgs::msg::PointCloud2 bad{};
    bad.header.frame_id = "sensor_link";
    pub->publish(bad);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    auto st = bridge.stats();
    check(st.invalid_count >= 1, "Malformed PointCloud2 safely rejected", "invalid=" + std::to_string(st.invalid_count));

    // Unsubscribe + re-subscribe stability
    bridge.unsubscribe();
    check(bridge.subscribe_pointcloud("/test_points_bamboviz", bamboviz::ros2::QosPreset::SensorData, 5),
          "Re-subscribe after unsubscribe succeeds");

    pub.reset();
    stf.reset();
    pub_node.reset();
    bridge.shutdown();
    check(!bridge.active(), "Clean ROS2 bridge shutdown");

    std::printf("\nTotal ROS2 integration failures: %d\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}

#include <Eigen/Geometry>
#include <geometry_msgs/msg/pose_stamped.hpp>
#include <geometry_msgs/msg/transform_stamped.hpp>
#include <rclcpp/rclcpp.hpp>
#include <sensor_msgs/msg/point_cloud2.hpp>
#include <tf2_ros/transform_broadcaster.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct KittiFrame {
    size_t index = 0;
    double time_s = 0.0;
    std::vector<uint8_t> bytes{};
    uint32_t point_count = 0;
    Eigen::Matrix4d T_map_velo = Eigen::Matrix4d::Identity();
};

bool load_calib_tr(const std::string& calib_path, Eigen::Matrix4d& out_tr) {
    out_tr = Eigen::Matrix4d::Identity();
    std::ifstream in(calib_path);
    if (!in) return false;
    std::string line;
    while (std::getline(in, line)) {
        if (line.rfind("Tr:", 0) == 0) {
            std::istringstream iss(line.substr(3));
            for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 4; ++c) {
                    if (!(iss >> out_tr(r, c))) return false;
                }
            }
            return true;
        }
    }
    return false;
}

std::vector<double> load_times(const std::string& times_path) {
    std::vector<double> t;
    std::ifstream in(times_path);
    double v = 0.0;
    while (in >> v) t.push_back(v);
    return t;
}

std::vector<Eigen::Matrix4d> load_poses(const std::string& poses_path) {
    std::vector<Eigen::Matrix4d> out;
    std::ifstream in(poses_path);
    if (!in) return out;
    while (true) {
        Eigen::Matrix4d m = Eigen::Matrix4d::Identity();
        bool ok = true;
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 4; ++c) {
                if (!(in >> m(r, c))) { ok = false; break; }
            }
            if (!ok) break;
        }
        if (!ok) break;
        out.push_back(m);
    }
    return out;
}

bool read_bin_file(const fs::path& p, std::vector<uint8_t>& out, uint32_t& out_count) {
    std::ifstream in(p, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const auto sz = in.tellg();
    if (sz <= 0 || (sz % 16) != 0) return false;
    in.seekg(0);
    out.resize(size_t(sz));
    in.read(reinterpret_cast<char*>(out.data()), sz);
    out_count = uint32_t(sz / 16);
    return true;
}

void set_xyzi_fields(sensor_msgs::msg::PointCloud2& msg, const std::string& frame_id) {
    msg.header.frame_id = frame_id;
    msg.height = 1;
    msg.is_bigendian = false;
    msg.is_dense = true;
    msg.point_step = 16;
    msg.fields.clear();
    auto add = [&](const char* n, uint32_t off) {
        sensor_msgs::msg::PointField f;
        f.name = n; f.offset = off; f.datatype = sensor_msgs::msg::PointField::FLOAT32; f.count = 1;
        msg.fields.push_back(f);
    };
    add("x", 0); add("y", 4); add("z", 8); add("intensity", 12);
}

} // namespace

int main(int argc, char** argv) {
    rclcpp::init(argc, argv);

    std::string kitti_root{};
    if (const char* env = std::getenv("KITTI_ROOT")) {
        kitti_root = env;
    }
    std::string seq_id = "07";
    std::string topic = "/kitti/points_raw";
    std::string frame_id = "velodyne";
    std::string fixed_frame = "map";
    double speed = 1.0;
    bool loop = false;
    bool reliable = true;
    bool publish_pose = false;
    size_t max_frames = 0; // 0 = all
    size_t ring_cap = 16;
    double duration_s = 0.0;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--kitti-root" && i + 1 < argc) kitti_root = argv[++i];
        else if (arg == "--sequence" && i + 1 < argc) seq_id = argv[++i];
        else if (arg == "--topic" && i + 1 < argc) topic = argv[++i];
        else if (arg == "--frame" && i + 1 < argc) frame_id = argv[++i];
        else if (arg == "--fixed-frame" && i + 1 < argc) fixed_frame = argv[++i];
        else if (arg == "--speed" && i + 1 < argc) speed = std::max(0.05, std::stod(argv[++i]));
        else if (arg == "--max-frames" && i + 1 < argc) max_frames = std::stoull(argv[++i]);
        else if (arg == "--prefetch" && i + 1 < argc) ring_cap = std::max<size_t>(2, std::stoull(argv[++i]));
        else if (arg == "--duration" && i + 1 < argc) duration_s = std::stod(argv[++i]);
        else if (arg == "--loop") loop = true;
        else if (arg == "--best-effort") reliable = false;
        else if (arg == "--publish-pose") publish_pose = true;
    }

    if (kitti_root.empty()) {
        std::fprintf(stderr,
                     "[kitti_pub] Missing dataset path. Pass --kitti-root <dir> or set KITTI_ROOT.\n");
        if (rclcpp::ok()) rclcpp::shutdown();
        return 1;
    }

    const fs::path velo_dir = fs::path(kitti_root) / "data_odometry_velodyne/sequences" / seq_id / "velodyne";
    const fs::path calib_path = fs::path(kitti_root) / "data_odometry_calib/sequences" / seq_id / "calib.txt";
    const fs::path times_path = fs::path(kitti_root) / "data_odometry_calib/sequences" / seq_id / "times.txt";
    const fs::path poses_path = fs::path(kitti_root) / "data_odometry_poses/poses" / (seq_id + ".txt");

    if (!fs::is_directory(velo_dir)) {
        std::fprintf(stderr, "[kitti_pub] Velodyne dir not found: %s\n", velo_dir.c_str());
        return 1;
    }

    std::vector<fs::path> bins;
    for (const auto& entry : fs::directory_iterator(velo_dir)) {
        if (entry.path().extension() == ".bin") bins.push_back(entry.path());
    }
    std::sort(bins.begin(), bins.end());
    if (max_frames > 0 && max_frames < bins.size()) bins.resize(max_frames);

    Eigen::Matrix4d Tr = Eigen::Matrix4d::Identity();
    const bool has_calib = load_calib_tr(calib_path.string(), Tr);
    const Eigen::Matrix4d Tr_inv = Tr.inverse();
    const auto times = load_times(times_path.string());
    const auto poses = load_poses(poses_path.string());

    std::printf("[kitti_pub] seq=%s bins=%zu calib=%d times=%zu poses=%zu speed=%.2fx loop=%d QoS=%s\n",
                seq_id.c_str(), bins.size(), int(has_calib), times.size(), poses.size(),
                speed, int(loop), reliable ? "Reliable" : "BestEffort");
    std::fflush(stdout);

    auto node = std::make_shared<rclcpp::Node>("bamboviz_kitti_publisher");
    rclcpp::QoS qos(5);
    if (reliable) qos.reliable().durability_volatile();
    else qos.best_effort().durability_volatile();
    auto pub = node->create_publisher<sensor_msgs::msg::PointCloud2>(topic, qos);
    auto tf_br = std::make_shared<tf2_ros::TransformBroadcaster>(node);
    rclcpp::Publisher<geometry_msgs::msg::PoseStamped>::SharedPtr pose_pub;
    if (publish_pose) {
        pose_pub = node->create_publisher<geometry_msgs::msg::PoseStamped>("/kitti/gt_pose", 10);
    }

    // Dedicated disk prefetch thread + bounded queue (separates disk I/O from publish timing).
    std::mutex q_mtx;
    std::condition_variable q_cv;
    std::deque<KittiFrame> queue;
    std::atomic<bool> stop_io{false};
    std::atomic<bool> io_done{false};
    std::atomic<double> total_io_ms{0.0};

    std::thread io_thread([&]() {
        size_t idx = 0;
        while (!stop_io.load(std::memory_order_acquire) && rclcpp::ok()) {
            if (idx >= bins.size()) {
                if (!loop) break;
                idx = 0;
            }
            KittiFrame f;
            f.index = idx;
            f.time_s = idx < times.size() ? times[idx] : (double(idx) * 0.1);
            const auto io0 = std::chrono::steady_clock::now();
            if (!read_bin_file(bins[idx], f.bytes, f.point_count)) {
                ++idx;
                continue;
            }
            const double io_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - io0).count();
            total_io_ms.store(total_io_ms.load() + io_ms, std::memory_order_relaxed);

            // KITTI odometry pose convention:
            //   poses[i] = T_{cam0(0), cam0(i)}
            //   Tr       = T_{cam0, velo}
            // Transform into frame-0 velodyne (right-handed X=fwd, Y=left, Z=up — ROS2 convention):
            //   T_{velo(0), velo(i)} = Tr^{-1} * T_{cam0(0), cam0(i)} * Tr
            if (has_calib && idx < poses.size()) {
                f.T_map_velo = Tr_inv * poses[idx] * Tr;
            }

            {
                std::unique_lock<std::mutex> lock(q_mtx);
                q_cv.wait(lock, [&]() { return queue.size() < ring_cap || stop_io.load(std::memory_order_acquire); });
                if (stop_io.load(std::memory_order_acquire)) break;
                queue.push_back(std::move(f));
            }
            q_cv.notify_one();
            ++idx;
        }
        io_done.store(true, std::memory_order_release);
        q_cv.notify_all();
    });

    sensor_msgs::msg::PointCloud2 msg;
    set_xyzi_fields(msg, frame_id);

    const auto start_tp = std::chrono::steady_clock::now();
    uint64_t pub_count = 0;
    double prev_seq_t = 0.0;
    bool have_prev_t = false;
    auto next_tp = start_tp;

    while (rclcpp::ok()) {
        if (duration_s > 0.0) {
            const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start_tp).count();
            if (elapsed >= duration_s) break;
        }
        KittiFrame frame;
        {
            std::unique_lock<std::mutex> lock(q_mtx);
            q_cv.wait_for(lock, std::chrono::milliseconds(50), [&]() {
                return !queue.empty() || io_done.load(std::memory_order_acquire);
            });
            if (queue.empty()) {
                if (io_done.load(std::memory_order_acquire)) break;
                continue;
            }
            frame = std::move(queue.front());
            queue.pop_front();
        }
        q_cv.notify_one();

        if (have_prev_t && frame.time_s > prev_seq_t) {
            const double dt = (frame.time_s - prev_seq_t) / speed;
            next_tp += std::chrono::microseconds(int64_t(dt * 1e6));
            std::this_thread::sleep_until(next_tp);
        } else {
            next_tp = std::chrono::steady_clock::now();
        }
        prev_seq_t = frame.time_s;
        have_prev_t = true;

        if (!rclcpp::ok()) break;
        try {
            const auto ros_now = node->now();
            geometry_msgs::msg::TransformStamped ts;
            ts.header.stamp = ros_now;
            ts.header.frame_id = fixed_frame;
            ts.child_frame_id = frame_id;
            ts.transform.translation.x = frame.T_map_velo(0, 3);
            ts.transform.translation.y = frame.T_map_velo(1, 3);
            ts.transform.translation.z = frame.T_map_velo(2, 3);
            const Eigen::Quaterniond q(frame.T_map_velo.block<3, 3>(0, 0));
            ts.transform.rotation.x = q.x();
            ts.transform.rotation.y = q.y();
            ts.transform.rotation.z = q.z();
            ts.transform.rotation.w = q.w();
            tf_br->sendTransform(ts);

            if (pose_pub) {
                geometry_msgs::msg::PoseStamped ps;
                ps.header.stamp = ros_now;
                ps.header.frame_id = fixed_frame;
                ps.pose.position.x = ts.transform.translation.x;
                ps.pose.position.y = ts.transform.translation.y;
                ps.pose.position.z = ts.transform.translation.z;
                ps.pose.orientation = ts.transform.rotation;
                pose_pub->publish(ps);
            }

            msg.header.stamp = ros_now;
            msg.width = frame.point_count;
            msg.row_step = frame.point_count * 16u;
            msg.data = std::move(frame.bytes);
            pub->publish(msg);
            ++pub_count;

            if (rclcpp::ok()) rclcpp::spin_some(node);
        } catch (const rclcpp::exceptions::RCLError&) {
            break;
        }
    }

    stop_io.store(true, std::memory_order_release);
    q_cv.notify_all();
    if (io_thread.joinable()) io_thread.join();

    const double total_s = std::max(1e-6, std::chrono::duration<double>(std::chrono::steady_clock::now() - start_tp).count());
    std::printf("[kitti_pub] Done. frames=%llu actual_hz=%.2f avg_io_ms=%.2f\n",
                static_cast<unsigned long long>(pub_count),
                double(pub_count) / total_s,
                pub_count > 0 ? total_io_ms.load() / double(pub_count) : 0.0);
    std::fflush(stdout);
    if (rclcpp::ok()) rclcpp::shutdown();
    return 0;
}

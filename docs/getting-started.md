# Getting Started

After completing [Installation](installation.md), you can explore `bamboviz` with or without ROS 2.

## 1. Run the Synthetic Point-Cloud Demo (No ROS 2 Required)

```bash
./build/bamboviz_app --points 1000000
```

Try a 5M-point cloud with larger quad points:

```bash
./build/bamboviz_app --points 5000000 --quad --point-size 2 --color-mode z
```

Headless offscreen snapshot verification (saves a PPM image):

```bash
./build/bamboviz_standalone --points 1000000 --ppm /tmp/bamboviz_1M.ppm
```

## 2. Run the Standalone `ExternalDawnSurface` Example

```bash
./build/examples/minimal_dawn_surface/minimal_dawn_surface
```

See [`examples/minimal_dawn_surface/README.md`](../examples/minimal_dawn_surface/README.md) for building it independently of the root project.

## 3. Visualize a Live ROS 2 `PointCloud2` Topic

In terminal 1, start the included synthetic ROS 2 test publisher:

```bash
source /opt/ros/jazzy/setup.bash
./build/bamboviz_test_publisher --topic /points_raw --points 500000 --rate 10 --reliable --static-tf
```

In terminal 2, launch `bamboviz_app` (built with `--ros2`):

```bash
source /opt/ros/jazzy/setup.bash
./build/bamboviz_app --ros-topic /points_raw --fixed-frame map --qos reliable
```

Or launch `./build/bamboviz_app` with no flags, switch **PointCloud → ROS2 Topic** in the sidebar, click **Refresh Topics & TF**, and pick your topic.

## 4. Play Back a KITTI Odometry Sequence (Optional)

If you have the KITTI Odometry dataset locally (not distributed with this repository):

```bash
export KITTI_ROOT=/path/to/kitti
source /opt/ros/jazzy/setup.bash
./build/bamboviz_kitti_publisher --sequence 07 --topic /kitti/points_raw --speed 1.0 --loop
```

In a second terminal:

```bash
source /opt/ros/jazzy/setup.bash
./build/bamboviz_app --ros-topic /kitti/points_raw --fixed-frame map --qos reliable --color-mode intensity
```

Next, read the [User Guide](user-guide.md) for camera controls, shortcuts, color modes, and TF policies.

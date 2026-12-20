"""BIAO 视觉节点 ROS 2 数据源（DartStudio 侧车）。

只订阅、不发布、不发串口，不修改 BIAO 节点任何行为：
  - /camera/debug_image          sensor_msgs/Image   标注画面（yaw 十字线/目标圈/FPS）→ MJPEG
  - /tx/target_state             std_msgs/UInt8      视觉真实发出的 0xA5 state
  - /tx/target_position          PointStamped        x=yaw_target(rad)，y=当前炮筒 yaw(无则 0)
  - /target_detected             std_msgs/Bool       最终检测状态（含卡尔曼预测）
  - /target_coordinates          Float64MultiArray   [x,y,z,distance]

在独立线程里跑一个最小 rclpy 执行器，并通过 VisionSnapshot.snapshot() 取最新快照，
避免和 DartStudio 的 asyncio 事件循环互相阻塞。
"""
from __future__ import annotations

import threading
import time
from typing import Callable, Optional

import cv2
import numpy as np


class VisionSnapshot:
    """最近一帧视觉数据（线程安全）。"""

    def __init__(self) -> None:
        self._lock = threading.Lock()
        self._frame_jpeg: bytes = b""
        self._frame_seq: int = 0
        self._frame_at: float = 0.0
        self._state: int = 0
        self._yaw_rad: float = 0.0
        self._yaw_at: float = 0.0
        self._direction: Optional[int] = None
        self._detected: bool = False
        self._coords: Optional[list] = None
        self._status: dict = {"connected": False, "topic_count": 0, "topics": {}, "error": ""}

    # ---- 写入侧 ----
    def set_frame(self, bgr: np.ndarray, quality: int = 75, max_width: int = 1280) -> None:
        h, w = bgr.shape[:2]
        if w > max_width:
            nh = max(1, int(h * max_width / w))
            bgr = cv2.resize(bgr, (max_width, nh), interpolation=cv2.INTER_AREA)
        ok, buf = cv2.imencode(".jpg", bgr, [int(cv2.IMWRITE_JPEG_QUALITY), int(quality)])
        if not ok:
            return
        with self._lock:
            self._frame_jpeg = buf.tobytes()
            self._frame_seq += 1
            self._frame_at = time.monotonic()

    def set_jpeg(self, jpeg: bytes) -> None:
        """直接接收节点压缩好的小尺寸 JPEG（优先路径，零解码开销）。"""
        if not jpeg:
            return
        with self._lock:
            self._frame_jpeg = bytes(jpeg)
            self._frame_seq += 1
            self._frame_at = time.monotonic()

    def set_tx_state(self, state: int) -> None:
        with self._lock:
            self._state = int(state) & 0xFF

    def set_tx_position(self, yaw_rad: float) -> None:
        with self._lock:
            self._yaw_rad = float(yaw_rad)
            self._yaw_at = time.monotonic()

    def set_direction(self, direction: Optional[int]) -> None:
        with self._lock:
            self._direction = direction

    def set_detected(self, detected: bool) -> None:
        with self._lock:
            self._detected = bool(detected)

    def set_coords(self, coords: list) -> None:
        with self._lock:
            self._coords = [float(v) for v in coords]

    def set_status(self, **kw) -> None:
        with self._lock:
            self._status.update(kw)

    def mark_topic(self, name: str) -> None:
        with self._lock:
            topics = self._status.setdefault("topics", {})
            topics[name] = topics.get(name, 0) + 1

    # ---- 读取侧 ----
    def snapshot(self) -> dict:
        with self._lock:
            now = time.monotonic()
            frame_age = (now - self._frame_at) if self._frame_at else None
            yaw_age = (now - self._yaw_at) if self._yaw_at else None
            return {
                "frame": self._frame_jpeg,
                "frame_seq": self._frame_seq,
                "frame_age_ms": None if frame_age is None else int(frame_age * 1000),
                "tx_state": self._state,
                "yaw_rad": self._yaw_rad,
                "yaw_age_ms": None if yaw_age is None else int(yaw_age * 1000),
                "direction": self._direction,
                "detected": self._detected,
                "coords": self._coords,
                "status": dict(self._status),
            }


class RosVisionSource:
    """在后台线程运行 rclpy，把 BIAO 节点话题汇聚到 VisionSnapshot。"""

    def __init__(
        self,
        snapshot: VisionSnapshot,
        node_name: str = "dartstudio_vision_bridge",
        max_fps: float = 8.0,
    ) -> None:
        self.snapshot = snapshot
        self.node_name = node_name
        self.max_fps = max_fps
        self._thread: Optional[threading.Thread] = None
        self._stop = threading.Event()
        self._node = None

    def start(self) -> None:
        if self._thread is not None and self._thread.is_alive():
            return
        self._stop.clear()
        self._thread = threading.Thread(target=self._run, name="ros-vision-source", daemon=True)
        self._thread.start()

    def stop(self) -> None:
        self._stop.set()
        if self._thread is not None:
            self._thread.join(timeout=3.0)
            self._thread = None

    def _run(self) -> None:  # pragma: no cover - 依赖真实 ROS 环境
        try:
            import rclpy
            from rclpy.executors import SingleThreadedExecutor
            from rclpy.node import Node
            from sensor_msgs.msg import Image, CompressedImage
            from std_msgs.msg import Bool, Float64MultiArray, UInt8
            from geometry_msgs.msg import PointStamped
            from rclpy.qos import QoSProfile, ReliabilityPolicy, HistoryPolicy
        except ImportError as exc:  # 无 ROS 环境时给出明确原因
            self.snapshot.set_status(error=f"rclpy 不可用: {exc}")
            return

        snap = self.snapshot
        try:
            rclpy.init(args=None)
        except Exception as exc:  # 已初始化等
            snap.set_status(error=f"rclpy 初始化失败: {exc}")
            return

        def on_image(msg: Image) -> None:
            try:
                # 限帧：图像 2592x1944 BGR，重编码开销大；默认最多 8 fps 送 Web
                now_m = time.monotonic()
                if now_m - getattr(on_image, "_last", 0.0) < 1.0 / max(1.0, self.max_fps):
                    return
                on_image._last = now_m
                buf = np.frombuffer(msg.data, dtype=np.uint8)
                if msg.encoding in ("bgr8", "8UC3"):
                    frame = buf.reshape((msg.height, msg.step // 3, 3))[:, : msg.width, :]
                elif msg.encoding in ("rgb8",):
                    frame = buf.reshape((msg.height, msg.step // 3, 3))[:, : msg.width, :][:, :, ::-1]
                elif msg.encoding in ("mono8", "8UC1"):
                    frame = buf.reshape((msg.height, msg.step))[:, : msg.width]
                    frame = cv2.cvtColor(frame, cv2.COLOR_GRAY2BGR)
                else:
                    return
                snap.set_frame(np.ascontiguousarray(frame))
                snap.mark_topic("debug_image")
            except Exception as exc:
                snap.set_status(error=f"图像解码失败: {exc}")

        def on_jpeg(msg: CompressedImage) -> None:
            try:
                snap.set_jpeg(msg.data)
                snap.mark_topic("debug_image_jpeg")
            except Exception as exc:
                snap.set_status(error=f"JPEG 接收失败: {exc}")

        def on_state(msg: UInt8) -> None:
            snap.set_tx_state(msg.data)
            snap.mark_topic("tx/target_state")

        def on_position(msg: PointStamped) -> None:
            snap.set_tx_position(msg.point.x)
            snap.mark_topic("camera/target_point")

        def on_direction(msg: UInt8) -> None:
            snap.set_direction(None if msg.data == 255 else int(msg.data))
            snap.mark_topic("tx/target_direction")

        def on_detected(msg: Bool) -> None:
            snap.set_detected(msg.data)
            snap.mark_topic("target_detected")

        def on_coords(msg: Float64MultiArray) -> None:
            snap.set_coords(list(msg.data))
            snap.mark_topic("target_coordinates")

        node = None
        executor = None
        try:
            node = Node(self.node_name)
            # 图像用 RELIABLE（BIAO 节点发布端也是默认 RELIABLE）；BEST_EFFORT 在发布端重启后偶发收不到帧
            image_qos = QoSProfile(
                depth=1, history=HistoryPolicy.KEEP_LAST,
                reliability=ReliabilityPolicy.RELIABLE,
            )
            # 优先：BIAO 节点发布的限频小尺寸 JPEG（/camera/debug_image_jpeg，20ms 解码成本）
            node.create_subscription(CompressedImage, "/camera/debug_image_jpeg", on_jpeg, 10)
            node.create_subscription(CompressedImage, "/debug_image_jpeg", on_jpeg, 10)
            raw_sub_added = False
            raw_topics = ("/camera/debug_image", "/debug_image")
            node.create_subscription(UInt8, "/tx/target_state", on_state, 10)
            node.create_subscription(UInt8, "/tx/target_direction", on_direction, 10)
            # BIAO 节点实际发布目标 yaw 的话题（launch 中 target_point -> camera/target_point，point.x = yaw_target_base rad）；
            # /tx/target_position 仅在旧调试路径保留，这里两个都订阅以防 remap 变化
            node.create_subscription(PointStamped, "/camera/target_point", on_position, 10)
            node.create_subscription(PointStamped, "/target_point", on_position, 10)
            node.create_subscription(PointStamped, "/tx/target_position", on_position, 10)
            node.create_subscription(Bool, "/target_detected", on_detected, 10)
            node.create_subscription(Float64MultiArray, "/target_coordinates", on_coords, 10)
            snap.set_status(connected=True, error="")
            executor = SingleThreadedExecutor()
            executor.add_node(node)
            started = time.monotonic()
            while not self._stop.is_set() and rclpy.ok():
                executor.spin_once(timeout_sec=0.1)
                # 兜底：节点若还是旧版、没有 JPEG 话题，3 秒后改订原始 Image 自行缩放编码
                if not raw_sub_added and time.monotonic() - started > 3.0:
                    topics = snap.snapshot()["status"].get("topics", {})
                    if topics.get("debug_image_jpeg", 0) == 0:
                        raw_sub_added = True
                        for topic in raw_topics:
                            node.create_subscription(Image, topic, on_image, image_qos)
        except Exception as exc:
            snap.set_status(error=f"ROS 订阅失败: {exc}")
        finally:
            snap.set_status(connected=False)
            try:
                if executor is not None:
                    executor.shutdown()
                if node is not None:
                    node.destroy_node()
            except Exception:
                pass
            try:
                rclpy.shutdown()
            except Exception:
                pass

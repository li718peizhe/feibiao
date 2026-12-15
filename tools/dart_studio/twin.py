"""复用 simulation/dart_sim/plant.py 的 MuJoCo 3D 嵌入式离屏数字孪生引擎。"""
from __future__ import annotations

import io
import math
import os
import queue
import struct
import sys
import threading
import time
import zlib
from dataclasses import dataclass
from typing import Dict, Optional, Tuple

import numpy as np

try:
    from PIL import Image
except ImportError:  # pragma: no cover
    Image = None  # type: ignore

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SIM_DIR = os.path.join(ROOT, "simulation")
if SIM_DIR not in sys.path:
    sys.path.insert(0, SIM_DIR)

K_YAW_LEAD = 0.004  # 与 dart_params.hpp 一致：yaw M2006 导程 4 mm
K_YAW_SLIDE_MID = 0.08  # simulation/dart_sim/params.py 中 yaw_slide_range=(0.0, 0.16) 的中点

CAMERA_PRESETS: Dict[str, Tuple[Tuple[float, float, float], float, float, float]] = {
    "近景": ((0.02, 0.25, 0.45), 1.3, -135.0, -20.0),
    "全景": ((0.0, 6.0, 1.0), 13.0, -150.0, -14.0),
    "侧面": ((0.0, 0.3, 0.4), 1.9, 180.0, -8.0),
    "俯视": ((0.0, 0.25, 0.45), 2.1, -90.0, -85.0),
}


def compute_yaw_slide(yaw_rad: float) -> float:
    """将固件 yaw_rad（以中点为 0）映射到 MuJoCo yaw_slide 绝对行程坐标（中点 0.08 m）。"""
    return K_YAW_SLIDE_MID + yaw_rad * K_YAW_LEAD / (2.0 * math.pi)


def encode_png_rgb(rgb: np.ndarray) -> bytes:
    """纯标准库 PNG 编码器（作为未安装 Pillow 时的兜底方案）。"""
    h, w, c = rgb.shape
    if c != 3:
        raise ValueError(f"Expected HxWx3 RGB array, got {rgb.shape}")
    raw = b"".join(b"\x00" + rgb[y].tobytes() for y in range(h))

    def chunk(tag: bytes, data: bytes) -> bytes:
        crc = zlib.crc32(tag + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", crc)

    ihdr = struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)
    idat = zlib.compress(raw, level=1)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", idat) + chunk(b"IEND", b"")


def encode_rgb_frame(rgb: np.ndarray, quality: int = 80, force_png: bool = False) -> Tuple[bytes, str]:
    """优先使用 Pillow 编码 JPEG；不可用时退回纯 stdlib PNG。"""
    if Image is not None and not force_png:
        buf = io.BytesIO()
        Image.fromarray(rgb).save(buf, format="JPEG", quality=quality)
        return buf.getvalue(), "image/jpeg"
    return encode_png_rgb(rgb), "image/png"


@dataclass
class TwinPose:
    slider: float = 0.0
    pitch: float = 0.0
    yaw_rad: float = 0.0
    arm_rad: float = 0.0
    latched: bool = False


class EmbeddedMujocoTwin:
    """单渲染线程嵌入式 MuJoCo 3D 孪生引擎（离屏渲染 + 相机交互 + 线程安全帧缓存）。"""

    def __init__(self, width: int = 640, height: int = 360, fps: int = 20) -> None:
        self.width = int(width)
        self.height = int(height)
        self._fps = max(1, min(30, int(fps)))
        self._paused = False
        self._wireframe = False
        self._pose = TwinPose()
        self._pose_lock = threading.Lock()
        self._cam_queue: queue.Queue = queue.Queue()

        self._frame_cond = threading.Condition()
        self._latest_bytes: bytes = b""
        self._latest_mime: str = "image/jpeg"
        self._frame_seq: int = 0
        self._subscribers: int = 0

        self._stop = threading.Event()
        self._thread: Optional[threading.Thread] = None

    def update_pose(
        self,
        slider: float,
        pitch: float,
        yaw_rad: float,
        arm_rad: float = 0.0,
        latched: bool = False,
    ) -> None:
        with self._pose_lock:
            self._pose = TwinPose(
                slider=slider,
                pitch=pitch,
                yaw_rad=yaw_rad,
                arm_rad=arm_rad,
                latched=latched,
            )

    def set_preset(self, name: str) -> None:
        if name in CAMERA_PRESETS:
            self._cam_queue.put(("preset", name))

    def reset_camera(self) -> None:
        self._cam_queue.put(("preset", "近景"))

    def mouse_drag(self, mode: str, dx: float, dy: float) -> None:
        self._cam_queue.put(("drag", mode, float(dx), float(dy)))

    def mouse_zoom(self, delta: float) -> None:
        self._cam_queue.put(("zoom", float(delta)))

    def set_render_options(
        self,
        fps: Optional[int] = None,
        paused: Optional[bool] = None,
        wireframe: Optional[bool] = None,
    ) -> None:
        if fps is not None:
            self._fps = max(1, min(30, int(fps)))
        if paused is not None:
            self._paused = bool(paused)
        if wireframe is not None:
            self._wireframe = bool(wireframe)
            self._cam_queue.put(("wireframe", self._wireframe))

    def add_subscriber(self) -> None:
        with self._frame_cond:
            self._subscribers += 1
        self.start_window()

    def remove_subscriber(self) -> None:
        with self._frame_cond:
            self._subscribers = max(0, self._subscribers - 1)

    def get_latest_frame(self) -> Tuple[bytes, str, int]:
        with self._frame_cond:
            return self._latest_bytes, self._latest_mime, self._frame_seq

    def wait_for_frame(self, last_seq: int, timeout: float = 0.5) -> Tuple[bytes, str, int]:
        with self._frame_cond:
            if self._frame_seq == last_seq:
                self._frame_cond.wait(timeout=timeout)
            return self._latest_bytes, self._latest_mime, self._frame_seq

    def start_window(self) -> None:
        if self._thread is not None and self._thread.is_alive():
            return
        self._stop.clear()
        self._thread = threading.Thread(target=self._run, daemon=True)
        self._thread.start()

    def stop(self) -> None:
        self._stop.set()
        if self._thread is not None:
            self._thread.join(timeout=2.0)
            self._thread = None

    @staticmethod
    def _apply_preset(cam, name: str) -> None:
        lookat, dist, az, el = CAMERA_PRESETS.get(name, CAMERA_PRESETS["近景"])
        cam.lookat[:] = lookat
        cam.distance = dist
        cam.azimuth = az
        cam.elevation = el

    def _drain_camera_cmds(self, mujoco, model, cam) -> None:
        while not self._cam_queue.empty():
            cmd = self._cam_queue.get_nowait()
            op = cmd[0]
            if op == "preset":
                self._apply_preset(cam, cmd[1])
            elif op == "drag":
                _, mode, dx, dy = cmd
                if mode == "pan":
                    action = mujoco.mjtMouse.mjMOUSE_MOVE_H
                else:
                    action = mujoco.mjtMouse.mjMOUSE_ROTATE_H
                mujoco.mjv_moveCamera(
                    model,
                    action,
                    dx / max(1, self.width),
                    dy / max(1, self.height),
                    cam,
                )
            elif op == "zoom":
                delta = cmd[1]
                cam.distance = max(0.35, min(25.0, cam.distance * (1.0 - delta * 0.001)))

    def _run(self) -> None:  # pragma: no cover
        import mujoco
        from dart_sim.plant import Plant

        plant = Plant()
        renderer = mujoco.Renderer(plant.m, height=self.height, width=self.width)
        cam = mujoco.MjvCamera()
        opt = mujoco.MjvOption()
        self._apply_preset(cam, "近景")

        try:
            while not self._stop.is_set():
                t0 = time.monotonic()
                self._drain_camera_cmds(mujoco, plant.m, cam)

                if not self._paused:
                    with self._pose_lock:
                        p = self._pose
                    yaw_slide = compute_yaw_slide(p.yaw_rad)
                    plant.set_latch(p.latched)
                    plant.set_config(
                        slider=p.slider,
                        pitch=p.pitch,
                        yaw_slide=yaw_slide,
                        arm=p.arm_rad,
                    )

                renderer.update_scene(plant.d, camera=cam, scene_option=opt)
                renderer.scene.flags[mujoco.mjtRndFlag.mjRND_WIREFRAME] = 1 if self._wireframe else 0
                rgb = renderer.render()
                encoded, mime = encode_rgb_frame(rgb)
                with self._frame_cond:
                    self._latest_bytes = encoded
                    self._latest_mime = mime
                    self._frame_seq += 1
                    self._frame_cond.notify_all()

                period = 1.0 / max(1, self._fps if self._subscribers > 0 else 5)
                dt = time.monotonic() - t0
                if period > dt:
                    time.sleep(period - dt)
        finally:
            renderer.close()


MujocoTwin = EmbeddedMujocoTwin

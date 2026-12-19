"""EmbeddedMujocoTwin、HTTP 推流接口与双向波形方向判定单元测试。"""
import math
import os
import sys
import unittest
import urllib.request

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))

from tools.dart_studio.server import StudioEngine, start_http_server  # noqa: E402
from tools.dart_studio.twin import (  # noqa: E402
    CAMERA_PRESETS,
    K_YAW_LEAD,
    K_YAW_SLIDE_MID,
    EmbeddedMujocoTwin,
    compute_yaw_slide,
    encode_png_rgb,
    encode_rgb_frame,
)


def classify_direction_py(values, times_s, direction=1, deadband=0.005):
    """与 web/scope.js 一致的近 100 ms 斜率死区方向判定参考实现。"""
    if len(values) < 2:
        return 0
    t_end = times_s[-1]
    ref_idx = 0
    for i in range(len(times_s) - 1, -1, -1):
        if t_end - times_s[i] >= 0.1:
            ref_idx = i
            break
    dt = t_end - times_s[ref_idx]
    if dt < 0.02:
        return 0
    slope = ((values[-1] - values[ref_idx]) * direction) / dt
    if slope > deadband:
        return 1
    if slope < -deadband:
        return -1
    return 0


class TestTwinAndScope(unittest.TestCase):
    def test_yaw_slide_midpoint_offset(self) -> None:
        self.assertAlmostEqual(compute_yaw_slide(0.0), K_YAW_SLIDE_MID, places=6)
        delta = 2.0 * math.pi
        self.assertAlmostEqual(compute_yaw_slide(delta), K_YAW_SLIDE_MID + K_YAW_LEAD, places=6)
        self.assertAlmostEqual(compute_yaw_slide(-delta), K_YAW_SLIDE_MID - K_YAW_LEAD, places=6)

    def test_png_and_jpeg_encoding(self) -> None:
        rgb = np.zeros((24, 32, 3), dtype=np.uint8)
        rgb[:, :, 1] = 180
        png_bytes = encode_png_rgb(rgb)
        self.assertTrue(png_bytes.startswith(b"\x89PNG\r\n\x1a\n"))

        jpg_bytes, mime = encode_rgb_frame(rgb)
        self.assertEqual(mime, "image/jpeg")
        self.assertTrue(jpg_bytes.startswith(b"\xff\xd8"))

        fb_bytes, fb_mime = encode_rgb_frame(rgb, force_png=True)
        self.assertEqual(fb_mime, "image/png")
        self.assertTrue(fb_bytes.startswith(b"\x89PNG"))

    def test_embedded_twin_offscreen_render_and_camera(self) -> None:
        twin = EmbeddedMujocoTwin(width=320, height=240, fps=15)
        twin.update_pose(slider=0.12, pitch=0.02, yaw_rad=1.5, arm_rad=0.0, latched=True)
        twin.start_window()
        try:
            data, mime, seq = twin.wait_for_frame(0, timeout=5.0)
            self.assertGreater(seq, 0)
            self.assertEqual(mime, "image/jpeg")
            self.assertTrue(data.startswith(b"\xff\xd8"))

            for preset in CAMERA_PRESETS:
                twin.set_preset(preset)
            twin.mouse_drag("rotate", 15.0, -10.0)
            twin.mouse_drag("pan", -8.0, 5.0)
            twin.mouse_zoom(120.0)
            twin.reset_camera()
            twin.set_render_options(fps=20, wireframe=True)
            twin.update_pose(slider=0.36, pitch=0.0, yaw_rad=0.0, latched=False)

            data2, _, seq2 = twin.wait_for_frame(seq, timeout=3.0)
            self.assertGreater(seq2, seq)
            self.assertTrue(data2.startswith(b"\xff\xd8"))
        finally:
            twin.stop()

    def test_http_twin_frame_endpoint(self) -> None:
        engine = StudioEngine()
        engine.twin = EmbeddedMujocoTwin(width=320, height=240, fps=15)
        srv = start_http_server(0, engine)
        port = srv.server_address[1]
        try:
            opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
            with opener.open(f"http://127.0.0.1:{port}/api/twin/frame", timeout=5.0) as resp:
                self.assertEqual(resp.status, 200)
                self.assertEqual(resp.headers.get("Content-Type"), "image/jpeg")
                body = resp.read()
                self.assertTrue(body.startswith(b"\xff\xd8"))
        finally:
            srv.shutdown()
            srv.server_close()
            engine.twin.stop()

    def test_direction_classification_and_flip(self) -> None:
        ts = [0.0, 0.05, 0.12]
        self.assertEqual(classify_direction_py([0.0, 0.01, 0.03], ts, direction=1, deadband=0.05), 1)
        self.assertEqual(classify_direction_py([0.03, 0.01, 0.0], ts, direction=1, deadband=0.05), -1)
        self.assertEqual(classify_direction_py([0.0, 0.001, 0.002], ts, direction=1, deadband=0.05), 0)
        self.assertEqual(classify_direction_py([0.0, 0.01, 0.03], ts, direction=-1, deadband=0.05), -1)


if __name__ == "__main__":
    unittest.main()

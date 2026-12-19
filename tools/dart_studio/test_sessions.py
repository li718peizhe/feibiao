"""DartStudio 本地录包、桥接状态和网页连接回归测试。"""
import asyncio
import json
import math
import os
import re
import socket
import struct
import sys
import tempfile
import unittest
import urllib.request
from contextlib import suppress
from pathlib import Path
from unittest.mock import patch

import websockets

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))

from tools.dart_studio import bridge_agent, server  # noqa: E402
from tools.dart_studio.protocol import (  # noqa: E402
    HostFrameParser,
    MsgType,
    StudioFrame,
    build_studio_frame,
    build_vision_frame,
    encode_hello_heartbeat,
    encode_param_set,
)


class RecordingTest(unittest.TestCase):
    def test_same_second_keeps_both_recordings(self):
        engine = server.StudioEngine()
        with tempfile.TemporaryDirectory() as tmp, patch.object(server, "RECORD_DIR", Path(tmp)), patch.object(server.time, "strftime", return_value="fixed"):
            paths = []
            for text in ("first", "second"):
                paths.append(Path(engine.start_record()))
                engine.record_fp.write(text)
                engine.stop_record()
            self.assertNotEqual(*paths)
            self.assertEqual([p.read_text() for p in paths], ["first", "second"])

    def test_bridge_frame_demux_atomic(self):
        v1 = build_vision_frame(1, 0.04363323, 1, 0, 0x56341200, 100)
        v2 = build_vision_frame(0, 0.0, 0, 0, 0x56341300, 0)
        s1 = build_studio_frame(MsgType.HELLO_HEARTBEAT, 1, encode_hello_heartbeat(50, True))
        s2 = build_studio_frame(MsgType.PARAM_SET, 2, encode_param_set(10, 0.125))
        vp = HostFrameParser()
        sp = HostFrameParser()
        vision_out = []
        studio_out = []
        v_chunks = [v1[:5], v1[5:] + v2[:3], v2[3:]]
        s_chunks = [s1[:4], s1[4:] + s2[:5], s2[5:]]
        for v_chunk, s_chunk in zip(v_chunks, s_chunks):
            vision_out.extend(bridge_agent.split_vision_frames(vp, v_chunk))
            studio_out.extend(bridge_agent.split_studio_frames(sp, s_chunk))
        self.assertEqual(vision_out, [v1, v2])
        self.assertEqual(studio_out, [s1, s2])

        p = HostFrameParser()
        self.assertEqual(bridge_agent.split_vision_frames(p, v1[:15]), [])
        self.assertEqual(bridge_agent.split_vision_frames(p, v1[15:]), [v1])
        p2 = HostFrameParser()
        self.assertEqual(bridge_agent.split_studio_frames(p2, s1[:-1]), [])
        self.assertEqual(bridge_agent.split_studio_frames(p2, s1[-1:]), [s1])
        p3 = HostFrameParser()
        self.assertEqual(bridge_agent.split_vision_frames(p3, v1[:14] + bytes([v1[14] ^ 0x01]) + v1[15:]), [])
        self.assertEqual(bridge_agent.split_vision_frames(p3, v1), [v1])
        self.assertEqual(bridge_agent.split_vision_frames(HostFrameParser(), s1), [])
        self.assertEqual(bridge_agent.split_studio_frames(HostFrameParser(), v1), [])


class SessionTest(unittest.IsolatedAsyncioTestCase):
    async def test_dispatch_telemetry_vision(self):
        engine = server.StudioEngine()
        sent = []

        async def observe(msg):
            sent.append(msg)

        engine.broadcast = observe
        payload = struct.pack(
            "<IfIHHHHHBBBB",
            1000, 0.1, 0x1234, 20, 5, 7, 1, 2, 0x07, 1, 1, 0,
        )
        await engine._dispatch_studio(StudioFrame(MsgType.TELEMETRY_VISION, 3, payload))
        self.assertEqual(len(sent), 1)
        msg = sent[0]
        self.assertEqual(msg["type"], "telemetry_vision")
        self.assertAlmostEqual(msg["yaw_rad"], 0.1, places=6)
        self.assertAlmostEqual(msg["yaw_deg"], math.degrees(0.1), places=6)
        self.assertTrue(msg["online"] and msg["ever_seen"] and msg["has_target"])
        self.assertFalse(msg["dir_sign_mismatch"])
        self.assertEqual(msg["direction_name"], "左侧")
        self.assertEqual(msg["distance_name"], "正常")
        self.assertEqual(
            (msg["board_ms"], msg["vision_ts_ms"], msg["t_offset_ms"], msg["age_ms"],
             msg["rx_ok"], msg["rx_invalid"], msg["rx_crc_errors"], msg["state"],
             msg["direction"], msg["distance_mode"]),
            (1000, 0x1234, 20, 5, 7, 1, 2, 1, 1, 0),
        )
        sent.clear()
        await engine._dispatch_studio(StudioFrame(MsgType.TELEMETRY_VISION, 4, payload[:25]))
        self.assertEqual(sent, [])
        await engine._dispatch_studio(StudioFrame(MsgType.TELEMETRY_VISION, 5, payload))
        self.assertEqual(sent[0]["type"], "telemetry_vision")

    async def test_bridge_unreachable_then_connected_then_lost(self):
        engine = server.StudioEngine()
        states = asyncio.Queue()

        async def observe(msg):
            if msg["type"] == "conn":
                states.put_nowait((msg.get("state"), msg["connected"]))

        async def peer(ws):
            await ws.wait_closed()

        engine.broadcast = observe
        poll = asyncio.create_task(engine.poll_loop())
        try:
            with socket.socket() as sock:
                sock.bind(("127.0.0.1", 0))
                url = "ws://127.0.0.1:%d" % sock.getsockname()[1]
                await engine.handle_ws_command(None, json.dumps({"action": "connect_bridge", "ws_url": url}))
                async def expect(state, connected):
                    self.assertEqual(await asyncio.wait_for(states.get(), 5), (state, connected))
                await expect("connecting", False)
                await expect("disconnected", False)
                async with websockets.serve(peer, sock=sock):
                    await expect("connected", True)
                await expect("disconnected", False)
        finally:
            poll.cancel()
            with suppress(asyncio.CancelledError):
                await poll
            await asyncio.to_thread(engine._close_transport)

    async def test_page_uses_bound_ws_port(self):
        ready = asyncio.get_running_loop().create_future()
        start_http = server.start_http_server

        def listen(*args, **kwargs):
            http = start_http(*args, **kwargs)
            ready.set_result((http.server_port, kwargs["ws_port"]))
            return http

        with patch.object(server, "start_http_server", listen), patch.object(server.EmbeddedMujocoTwin, "start_window"):
            task = asyncio.create_task(server.run_server(0, 0))
            try:
                http_port, port = await asyncio.wait_for(ready, 3)
                base = f"http://127.0.0.1:{http_port}"

                opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))

                def get(path):
                    with opener.open(base + path, timeout=3) as response:
                        return response.read().decode()

                html = await asyncio.to_thread(get, "/")
                self.assertIn('<script src="/studio-socket.js"></script>', html)
                script = await asyncio.to_thread(get, "/studio-socket.js")
                match = re.search(r"ws://\$\{location.hostname\}:(\d+)/", script)
                self.assertIsNotNone(match)
                self.assertEqual(int(match[1]), port)
                async with websockets.connect(f"ws://127.0.0.1:{match[1]}/", proxy=None) as ws:
                    await ws.send(json.dumps({"action": "export_diff"}))
                    self.assertEqual(json.loads(await asyncio.wait_for(ws.recv(), 2))["type"], "diff")
            finally:
                task.cancel()
                with suppress(asyncio.CancelledError):
                    await task

"""DartStudio 本地录包、桥接状态和网页连接回归测试。"""
import asyncio
import json
import re
import socket
import tempfile
import unittest
import urllib.request
from contextlib import suppress
from pathlib import Path
from unittest.mock import patch

import websockets

from . import server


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


class SessionTest(unittest.IsolatedAsyncioTestCase):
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

                def get(path):
                    with urllib.request.urlopen(base + path, timeout=3) as response:
                        return response.read().decode()

                html = await asyncio.to_thread(get, "/")
                self.assertIn('<script src="/studio-socket.js"></script>', html)
                script = await asyncio.to_thread(get, "/studio-socket.js")
                match = re.search(r"ws://\$\{location.hostname\}:(\d+)/", script)
                self.assertIsNotNone(match)
                self.assertEqual(int(match[1]), port)
                async with websockets.connect(f"ws://127.0.0.1:{match[1]}/") as ws:
                    await ws.send(json.dumps({"action": "export_diff"}))
                    self.assertEqual(json.loads(await asyncio.wait_for(ws.recv(), 2))["type"], "diff")
            finally:
                task.cancel()
                with suppress(asyncio.CancelledError):
                    await task

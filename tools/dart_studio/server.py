"""DartStudio Python HTTP + WebSocket 上位机后端（含录包、回放与 dart_params.hpp diff 导出）。"""
from __future__ import annotations

import argparse
import asyncio
import dataclasses
import functools
import http.server
import json
import math
import os
import sys
import tempfile
import threading
import time
from pathlib import Path
from typing import Dict, List, Optional, Set

import websockets

# BIAO 视觉数据源位于 tools/ 下（与本包同级目录的上一层）
_TOOLS_DIR = str(Path(__file__).resolve().parent.parent)
if _TOOLS_DIR not in sys.path:
    sys.path.insert(0, _TOOLS_DIR)
try:
    from vision_ros_source import RosVisionSource, VisionSnapshot
except ImportError:  # pragma: no cover - 独立发布 dart_studio 时可缺失
    RosVisionSource = None  # type: ignore
    VisionSnapshot = None  # type: ignore

from .protocol import (
    ACK_STATUS_NAMES,
    RS485_BAUD_RATES,
    RS485_CFG_STATUS_NAMES,
    VISION_DIRECTION_NAMES,
    VISION_DISTANCE_NAMES,
    MsgType,
    ParamInfo,
    StudioFrame,
    build_studio_frame,
    decode_hello_ack,
    decode_param_ack,
    decode_param_info,
    decode_rs485_cfg_status,
    decode_telemetry_event,
    decode_telemetry_fast,
    decode_telemetry_vision,
    decode_actuator_ack,
    encode_hello_heartbeat,
    encode_actuator_cmd,
    encode_actuator_release_all,
    encode_param_set,
    encode_rs485_baud_migrate,
    encode_rs485_cfg_write,
)
from .transport import (
    NetworkBridgeTransport,
    ReplayTransport,
    SerialTransport,
    Transport,
    list_serial_ports,
)
from .twin import EmbeddedMujocoTwin

WEB_DIR = Path(__file__).parent / "web"
RECORD_DIR = Path(__file__).parent / "recordings"


def generate_dart_params_diff(params: Dict[int, ParamInfo]) -> str:
    """根据当前已修改的 RAM 参数生成可直接回填 dart_params.hpp 的差异摘要。"""
    changed = [p for p in sorted(params.values(), key=lambda x: x.param_id)
               if abs(p.current_val - p.default_val) > 1e-6]
    if not changed:
        return "// 当前所有可调参数均与 dart_params.hpp 默认值一致。"
    lines = ["// DartStudio 参数调优导出摘要（请核对后回填至 dart_params.hpp）："]
    for p in changed:
        lines.append(f"// {p.name}: {p.default_val:.6g} -> {p.current_val:.6g}")
    return "\n".join(lines)


class StudioEngine:
    def __init__(self) -> None:
        self.transport: Optional[Transport] = None
        self.last_bridge_state = None
        self.clients: Set[object] = set()
        self.params: Dict[int, ParamInfo] = {}
        self.schema_hash: Optional[int] = None
        self.telem_hz: int = 50
        self.mute_text: bool = True
        self.seq: int = 0
        self.twin = EmbeddedMujocoTwin()
        self.last_heartbeat_tx: float = 0.0
        self.record_fp = None
        self.record_t0: float = 0.0
        self.record_path: Optional[str] = None
        self.loop: Optional[asyncio.AbstractEventLoop] = None
        # BIAO 视觉数据源（ROS 2 sidecar）；由 run_server 按需启动
        self.vision: Optional[object] = VisionSnapshot() if VisionSnapshot is not None else None
        self.vision_source: Optional[object] = None
        self.twin_available = True  # MuJoCo 不可用时为 False，HTTP 端点直接 503

    def next_seq(self) -> int:
        self.seq = (self.seq + 1) & 0xFF
        return self.seq

    def send_studio(self, msg_type: int, payload: bytes = b"") -> None:
        if self.transport and self.transport.is_open:
            frame = build_studio_frame(msg_type, self.next_seq(), payload)
            self.transport.send_bytes(frame)

    def start_record(self) -> str:
        RECORD_DIR.mkdir(parents=True, exist_ok=True)
        self.record_fp = tempfile.NamedTemporaryFile(
            "w", encoding="utf-8", dir=RECORD_DIR, delete=False,
            prefix=time.strftime("dart_rec_%Y%m%d_%H%M%S_"), suffix=".jsonl",
        )
        self.record_t0 = time.monotonic()
        self.record_path = self.record_fp.name
        return self.record_path

    def stop_record(self) -> Optional[str]:
        p = self.record_path
        if self.record_fp is not None:
            self.record_fp.close()
            self.record_fp = None
        self.record_path = None
        return p

    async def broadcast(self, obj: dict) -> None:
        if not self.clients:
            return
        msg = json.dumps(obj, ensure_ascii=False)
        dead = []
        for ws in list(self.clients):
            try:
                await ws.send(msg)  # type: ignore[attr-defined]
            except Exception:
                dead.append(ws)
        for ws in dead:
            self.clients.discard(ws)
        if dead and not self.clients:
            self.send_studio(MsgType.ACTUATOR_RELEASE_ALL)

    async def handle_ws_command(self, ws, raw: str) -> None:
        try:
            cmd = json.loads(raw)
        except Exception:
            return
        action = cmd.get("action")
        if action == "list_ports":
            await ws.send(json.dumps({"type": "ports", "ports": list_serial_ports()}, ensure_ascii=False))
        elif action == "connect_serial":
            self._close_transport()
            t = SerialTransport(cmd["port"], int(cmd.get("baud", 115200)))
            t.open()
            self.transport = t
            self.params.clear()
            self.send_studio(MsgType.HELLO_HEARTBEAT, encode_hello_heartbeat(self.telem_hz, self.mute_text))
            self.send_studio(MsgType.PARAM_LIST)
            await self.broadcast({"type": "conn", "connected": True, "mode": f"serial:{cmd['port']}"})
        elif action == "connect_bridge":
            self._close_transport()
            t = NetworkBridgeTransport(cmd["ws_url"])
            self.transport = t
            self.params.clear()
            self.last_bridge_state = "connecting"
            t.open()
            await self.broadcast(self.bridge_message(t, "connecting"))
        elif action == "connect_replay":
            self._close_transport()
            t = ReplayTransport(cmd["path"], float(cmd.get("speed", 1.0)))
            t.open()
            self.transport = t
            await self.broadcast({"type": "conn", "connected": True, "mode": f"replay:{cmd['path']}"})
        elif action == "disconnect":
            if self.transport and self.transport.is_open:
                self.send_studio(MsgType.HELLO_HEARTBEAT, encode_hello_heartbeat(0, False))
            self._close_transport()
            await self.broadcast({"type": "conn", "connected": False, "mode": "disconnected"})
        elif action == "set_telem_hz":
            self.telem_hz = int(cmd.get("telem_hz", 50))
            self.mute_text = bool(cmd.get("mute_text", True))
            self.send_studio(MsgType.HELLO_HEARTBEAT, encode_hello_heartbeat(self.telem_hz, self.mute_text))
        elif action == "actuator_cmd":
            try:
                target, op = int(cmd["target"]), int(cmd["op"])
                value, speed = float(cmd.get("value", 0)), float(cmd.get("speed", 0))
                if target not in (1, 2, 3) or op not in (0, 1, 2) or not all(map(math.isfinite, (value, speed))):
                    return
                payload = encode_actuator_cmd(target, op, value, speed)
            except (KeyError, ValueError, TypeError, OverflowError):
                return
            self.send_studio(MsgType.ACTUATOR_CMD, payload)
        elif action == "actuator_release_all":
            self.send_studio(MsgType.ACTUATOR_RELEASE_ALL, encode_actuator_release_all())
        elif action == "param_list":
            self.params.clear()
            self.send_studio(MsgType.PARAM_LIST)
        elif action == "param_set":
            pid = int(cmd["param_id"])
            val = float(cmd["value"])
            self.send_studio(MsgType.PARAM_SET, encode_param_set(pid, val))
        elif action == "param_reset":
            self.send_studio(MsgType.PARAM_RESET)
            self.send_studio(MsgType.PARAM_LIST)
        elif action == "rs485_cfg_read":
            self.send_studio(MsgType.RS485_CFG_READ)
        elif action == "rs485_cfg_write":
            flags = int(cmd.get("flags", 0x07))
            ad_speed = int(cmd.get("ad_speed", 2))
            filter_val = int(cmd.get("filter", 1))
            zero_track = int(cmd.get("zero_track", 0))
            self.send_studio(
                MsgType.RS485_CFG_WRITE,
                encode_rs485_cfg_write(flags, ad_speed, filter_val, zero_track),
            )
        elif action == "rs485_baud_migrate":
            target_baud_code = int(cmd.get("target_baud_code", 5))
            self.send_studio(
                MsgType.RS485_BAUD_MIGRATE,
                encode_rs485_baud_migrate(target_baud_code),
            )
        elif action == "start_twin":
            if self.twin_available:
                self.twin.start_window()
        elif action == "stop_twin":
            self.twin.stop()
        elif action == "twin_camera":
            op = cmd.get("op")
            if op == "preset":
                self.twin.set_preset(str(cmd.get("name", "近景")))
            elif op == "drag":
                self.twin.mouse_drag(
                    str(cmd.get("mode", "rotate")),
                    float(cmd.get("dx", 0.0)),
                    float(cmd.get("dy", 0.0)),
                )
            elif op == "zoom":
                self.twin.mouse_zoom(float(cmd.get("delta", 0.0)))
            elif op == "reset":
                self.twin.reset_camera()
        elif action == "twin_options":
            self.twin.set_render_options(
                fps=cmd.get("fps"),
                paused=cmd.get("paused"),
                wireframe=cmd.get("wireframe"),
            )
        elif action == "start_record":
            p = self.start_record()
            await ws.send(json.dumps({"type": "record", "recording": True, "path": p}, ensure_ascii=False))
        elif action == "stop_record":
            p = self.stop_record()
            await ws.send(json.dumps({"type": "record", "recording": False, "path": p}, ensure_ascii=False))
        elif action == "export_diff":
            diff_text = generate_dart_params_diff(self.params)
            await ws.send(json.dumps({"type": "diff", "text": diff_text}, ensure_ascii=False))

    @staticmethod
    def bridge_message(bridge, state):
        return {"type": "conn", "connected": state == "connected", "state": state,
                "mode": f"bridge:{bridge.ws_url}"}

    def _close_transport(self) -> None:
        if self.transport is not None:
            try:
                self.send_studio(MsgType.ACTUATOR_RELEASE_ALL)
                self.transport.close()
            finally:
                self.transport = None

    async def poll_loop(self) -> None:  # pragma: no cover
        while True:
            now = time.monotonic()
            if isinstance(self.transport, NetworkBridgeTransport):
                state = self.transport.state
                if state != self.last_bridge_state:
                    self.last_bridge_state = state
                    await self.broadcast(self.bridge_message(self.transport, state))
            if self.transport and self.transport.is_open:
                if not isinstance(self.transport, ReplayTransport) and now - self.last_heartbeat_tx >= 1.0:
                    self.last_heartbeat_tx = now
                    self.send_studio(MsgType.HELLO_HEARTBEAT, encode_hello_heartbeat(self.telem_hz, self.mute_text))

                for kind, obj in self.transport.read_frames():
                    if kind != "studio":
                        continue
                    sf: StudioFrame = obj  # type: ignore[assignment]
                    if self.record_fp is not None:
                        raw = build_studio_frame(sf.msg_type, sf.seq, sf.payload)
                        self.record_fp.write(
                            json.dumps({"t": round(now - self.record_t0, 4), "hex": raw.hex()}) + "\n"
                        )
                    await self._dispatch_studio(sf)
                # 串口/回放中途断开（如 USB CDC 被拔或被其它进程抢占）：通知前端并清理
                if self.transport is not None and not self.transport.is_open:
                    was_serial = isinstance(self.transport, SerialTransport)
                    self._close_transport()
                    if was_serial:
                        await self.broadcast({"type": "conn", "connected": False, "mode": "disconnected"})
            await self._poll_vision(now)
            await asyncio.sleep(0.01)

    def probe_twin(self) -> bool:
        """检测本机是否具备 MuJoCo 孪生渲染能力（缺 mujoco/simulation 时禁用面板）。"""
        try:
            import importlib.util
            if importlib.util.find_spec("mujoco") is None:
                self.twin_available = False
                return False
            from .twin import SIM_DIR  # noqa: F401  (保证 simulation 路径可导入)
            if not os.path.isdir(SIM_DIR):
                self.twin_available = False
                return False
            self.twin_available = True
            return True
        except Exception:
            self.twin_available = False
            return False

    async def vision_status_message(self) -> dict:
        """BIAO ROS 视觉源状态（供前端状态灯与 /api/vision/status）。"""
        if self.vision is None:
            return {"type": "vision_status", "available": False, "connected": False,
                    "error": "vision_ros_source 不可用", "frame_age_ms": None,
                    "tx_state": 0, "yaw_rad": 0.0, "yaw_age_ms": None, "detected": False}
        snap = self.vision.snapshot()
        return {"type": "vision_status", "available": True, **snap["status"],
                "frame_age_ms": snap["frame_age_ms"], "frame_seq": snap["frame_seq"],
                "tx_state": snap["tx_state"], "yaw_rad": snap["yaw_rad"],
                "yaw_age_ms": snap["yaw_age_ms"], "detected": snap["detected"],
                "direction": snap.get("direction")}

    async def _poll_vision(self, now: float) -> None:
        """把 BIAO 视觉源的 ROS 话题低频转成 Studio 遥测消息，供前端复用。"""
        if self.vision is None or now - getattr(self, "_last_vision_bcast", 0.0) < 0.05:
            return
        self._last_vision_bcast = now
        msg = await self.vision_status_message()
        snap = self.vision.snapshot()
        topics = msg.get("topics") or {}
        has_frame = snap["frame_age_ms"] is not None and snap["frame_age_ms"] <= 1500
        has_yaw = snap["yaw_age_ms"] is not None and snap["yaw_age_ms"] <= 1500
        detected = bool(snap["detected"])
        tx_available = topics.get("tx/target_state", 0) > 0
        has_target = bool(msg["tx_state"] == 1 or detected)
        if not has_frame and not has_yaw and not msg.get("connected"):
            return
        # 方向：优先用 BIAO 实际发送的 direction（/tx/target_direction，含稳定正对=0）；
        # 旧版节点无该话题时退回按 yaw 符号估算（yaw>0 左 1、yaw<0 右 2）
        if has_target and snap.get("direction") in (0, 1, 2):
            direction = int(snap["direction"])
        else:
            direction = (1 if snap["yaw_rad"] > 0 else 2) if (has_target and has_yaw) else 0
        await self.broadcast({
            **msg,
            "type": "vision_biao",
            "vision_ts_ms": int(now * 1000) & 0xFFFFFFFF,
            "age_ms": snap["yaw_age_ms"] if snap["yaw_age_ms"] is not None else 65535,
            "direction": direction,
            "direction_name": VISION_DIRECTION_NAMES.get(direction, str(direction)),
            "has_target": has_target,
            "tx_available": tx_available,
            "online": bool(has_frame or has_yaw or msg.get("connected")),
        })

    async def _dispatch_studio(self, sf: StudioFrame) -> None:
        if sf.msg_type == MsgType.HELLO_ACK and len(sf.payload) >= 8:
            ack = decode_hello_ack(sf.payload)
            schema_changed = (
                self.schema_hash is not None and ack.param_schema_hash != self.schema_hash
            )
            if schema_changed:
                self.params.clear()
            self.schema_hash = ack.param_schema_hash
            if not self.params and not isinstance(self.transport, ReplayTransport):
                self.send_studio(MsgType.PARAM_LIST)
            await self.broadcast({
                "type": "hello_ack",
                "schema_changed": schema_changed,
                **dataclasses.asdict(ack),
            })
        elif sf.msg_type == MsgType.TELEMETRY_FAST and len(sf.payload) >= 91:
            tf = decode_telemetry_fast(sf.payload)
            slider_mid = 0.5 * (tf.slider_l_pos + tf.slider_r_pos)
            latched = tf.latch_state == 1
            self.twin.update_pose(slider=slider_mid, pitch=tf.pitch_pos,
                                  yaw_rad=tf.yaw_pos, arm_rad=tf.arm_pos, latched=latched)
            await self.broadcast({"type": "telemetry_fast", **dataclasses.asdict(tf)})
        elif sf.msg_type == MsgType.ACTUATOR_ACK and len(sf.payload) >= 10:
            ack = decode_actuator_ack(sf.payload)
            await self.broadcast({"type": "actuator_ack", **dataclasses.asdict(ack), "status": int(ack.status)})
        elif sf.msg_type == MsgType.TELEMETRY_EVENT and len(sf.payload) >= 50:
            evt = decode_telemetry_event(sf.payload)
            await self.broadcast({"type": "telemetry_event", **dataclasses.asdict(evt)})
        elif sf.msg_type == MsgType.TELEMETRY_VISION and len(sf.payload) >= 26:
            tv = decode_telemetry_vision(sf.payload)
            await self.broadcast({
                "type": "telemetry_vision",
                **dataclasses.asdict(tv),
                "yaw_deg": math.degrees(tv.yaw_rad),
                "online": tv.online,
                "ever_seen": tv.ever_seen,
                "has_target": tv.has_target,
                "dir_sign_mismatch": tv.dir_sign_mismatch,
                "direction_name": VISION_DIRECTION_NAMES.get(tv.direction, str(tv.direction)),
                "distance_name": VISION_DISTANCE_NAMES.get(tv.distance_mode, str(tv.distance_mode)),
            })
        elif sf.msg_type == MsgType.PARAM_INFO and len(sf.payload) >= 46:
            pi = decode_param_info(sf.payload)
            self.params[pi.param_id] = pi
            await self.broadcast({"type": "param_info", **dataclasses.asdict(pi)})
        elif sf.msg_type == MsgType.PARAM_ACK and len(sf.payload) >= 7:
            pa = decode_param_ack(sf.payload)
            if pa.param_id in self.params and pa.status in (0, 1):
                self.params[pa.param_id].current_val = pa.actual_value
            await self.broadcast({
                "type": "param_ack",
                "param_id": pa.param_id,
                "actual_value": pa.actual_value,
                "status": int(pa.status),
                "status_name": ACK_STATUS_NAMES.get(pa.status, "UNKNOWN"),
            })
        elif sf.msg_type == MsgType.RS485_CFG_STATUS and len(sf.payload) >= 32:
            st = decode_rs485_cfg_status(sf.payload)
            await self.broadcast({
                "type": "rs485_cfg_status",
                "status": int(st.status),
                "status_name": RS485_CFG_STATUS_NAMES.get(st.status, "UNKNOWN"),
                "active_baud_code": st.active_baud_code,
                "active_baud": RS485_BAUD_RATES.get(st.active_baud_code, 0),
                "op_type": st.op_type,
                "flags": st.flags,
                "mixed_baud": st.mixed_baud,
                "right": dataclasses.asdict(st.right),
                "left": dataclasses.asdict(st.left),
            })


class StudioHTTPHandler(http.server.SimpleHTTPRequestHandler):
    engine: Optional[StudioEngine] = None
    ws_port: int

    def log_message(self, format: str, *args) -> None:  # pragma: no cover
        if args and isinstance(args[0], str) and ("/api/twin/" in args[0] or "/api/vision/" in args[0]):
            return
        super().log_message(format, *args)

    def do_GET(self) -> None:
        path = self.path.split("?", 1)[0]
        if path == "/studio-socket.js":
            script = f"const ws = new WebSocket(`ws://${{location.hostname}}:{self.ws_port}/`);".encode()
            self.send_response(200)
            self.send_header("Content-Type", "text/javascript; charset=utf-8")
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Length", str(len(script)))
            self.end_headers()
            self.wfile.write(script)
            return
        if path == "/api/twin/frame" and self.engine is not None:
            self._handle_twin_frame()
            return
        if path == "/api/twin/stream.mjpg" and self.engine is not None:
            self._handle_twin_stream()
            return
        if path == "/api/vision/frame" and self.engine is not None:
            self._handle_vision_frame()
            return
        if path == "/api/vision/stream.mjpg" and self.engine is not None:
            self._handle_vision_stream()
            return
        if path == "/api/vision/status" and self.engine is not None:
            self._handle_vision_status()
            return
        super().do_GET()

    def _handle_vision_status(self) -> None:
        assert self.engine is not None
        import asyncio as _asyncio
        msg = _asyncio.run(self.engine.vision_status_message())
        body = json.dumps(msg, ensure_ascii=False).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Cache-Control", "no-store")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def _vision_snapshot(self):
        assert self.engine is not None and self.engine.vision is not None
        return self.engine.vision.snapshot()

    def _handle_vision_frame(self) -> None:
        snap = self._vision_snapshot()
        if not snap["frame"]:
            self.send_error(503, "Vision frame not ready")
            return
        self.send_response(200)
        self.send_header("Content-Type", "image/jpeg")
        self.send_header("Content-Length", str(len(snap["frame"])))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(snap["frame"])

    def _handle_vision_stream(self) -> None:
        self.send_response(200)
        self.send_header("Content-Type", "multipart/x-mixed-replace; boundary=frame")
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        last_seq = -1
        try:
            while True:
                snap = self._vision_snapshot()
                data, seq = snap["frame"], snap["frame_seq"]
                if not data or seq == last_seq:
                    time.sleep(0.02)
                    continue
                last_seq = seq
                header = (
                    "--frame\r\n"
                    "Content-Type: image/jpeg\r\n"
                    f"Content-Length: {len(data)}\r\n\r\n"
                ).encode("ascii")
                self.wfile.write(header)
                self.wfile.write(data)
                self.wfile.write(b"\r\n")
                self.wfile.flush()
        except (BrokenPipeError, ConnectionResetError, OSError):
            pass

    def _handle_twin_frame(self) -> None:
        assert self.engine is not None
        if not self.engine.twin_available:
            self.send_error(503, "MuJoCo twin unavailable on this host")
            return
        twin = self.engine.twin
        twin.start_window()
        data, mime, seq = twin.get_latest_frame()
        if not data:
            data, mime, seq = twin.wait_for_frame(seq, timeout=2.0)
        if not data:
            self.send_error(503, "Twin frame not ready (mujoco/simulation missing?)")
            return
        self.send_response(200)
        self.send_header("Content-Type", mime)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(data)

    def _handle_twin_stream(self) -> None:
        assert self.engine is not None
        twin = self.engine.twin
        twin.add_subscriber()
        self.send_response(200)
        self.send_header("Content-Type", "multipart/x-mixed-replace; boundary=frame")
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        last_seq = -1
        try:
            while True:
                data, mime, seq = twin.wait_for_frame(last_seq, timeout=0.5)
                if not data or seq == last_seq:
                    continue
                last_seq = seq
                header = (
                    f"--frame\r\n"
                    f"Content-Type: {mime}\r\n"
                    f"Content-Length: {len(data)}\r\n\r\n"
                ).encode("ascii")
                self.wfile.write(header)
                self.wfile.write(data)
                self.wfile.write(b"\r\n")
                self.wfile.flush()
        except (BrokenPipeError, ConnectionResetError, OSError):
            pass
        finally:
            twin.remove_subscriber()


def start_http_server(
    port: int, engine: Optional[StudioEngine] = None, *, ws_port: int = 8761,
    bind: str = "127.0.0.1",
) -> http.server.ThreadingHTTPServer:  # pragma: no cover
    class _Handler(StudioHTTPHandler):
        pass

    _Handler.engine = engine
    _Handler.ws_port = ws_port
    handler = functools.partial(_Handler, directory=str(WEB_DIR))
    srv = http.server.ThreadingHTTPServer((bind, port), handler)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv


async def run_server(
    http_port: int = 8760,
    ws_port: int = 8761,
    bind: str = "127.0.0.1",
    vision: bool = True,
) -> None:  # pragma: no cover
    engine = StudioEngine()
    if engine.probe_twin():
        engine.twin.start_window()
    else:
        print("MuJoCo 3D 孪生不可用（缺少 mujoco 或 simulation/），已禁用该面板渲染")
    if vision and RosVisionSource is not None and engine.vision is not None:
        engine.vision_source = RosVisionSource(engine.vision)
        engine.vision_source.start()

    async def ws_handler(ws):
        engine.clients.add(ws)
        try:
            if isinstance(engine.transport, NetworkBridgeTransport):
                await ws.send(json.dumps(engine.bridge_message(engine.transport, engine.transport.state)))
            async for msg in ws:
                if isinstance(msg, str):
                    await engine.handle_ws_command(ws, msg)
        finally:
            engine.clients.discard(ws)
            if not engine.clients:
                engine.send_studio(MsgType.ACTUATOR_RELEASE_ALL)

    async with websockets.serve(ws_handler, bind, ws_port) as endpoint:
        ws_port = endpoint.sockets[0].getsockname()[1]
        http = start_http_server(http_port, engine, ws_port=ws_port, bind=bind)
        print(f"DartStudio Web UI: http://{bind}:{http.server_port}/")
        print(f"DartStudio WebSocket: ws://{bind}:{ws_port}/")
        if engine.vision_source is not None:
            print(f"BIAO 视觉源: ROS 2 话题 /camera/debug_image + /tx/*（--no-vision 可关闭）")
        try:
            await engine.poll_loop()
        finally:
            await asyncio.to_thread(http.shutdown)
            http.server_close()
            if engine.vision_source is not None:
                engine.vision_source.stop()
            engine.twin.stop()


def main() -> None:
    ap = argparse.ArgumentParser(description="DartStudio 上位机服务")
    ap.add_argument("--http-port", type=int, default=8760)
    ap.add_argument("--ws-port", type=int, default=8761)
    ap.add_argument("--bind", default="127.0.0.1",
                    help="监听地址；用 0.0.0.0 允许局域网浏览器访问")
    ap.add_argument("--no-vision", action="store_true",
                    help="不启动 BIAO ROS 2 视觉源（默认启动）")
    args = ap.parse_args()
    asyncio.run(run_server(args.http_port, args.ws_port, args.bind, not args.no_vision))


if __name__ == "__main__":
    main()

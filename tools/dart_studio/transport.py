"""链路无关传输抽象：SerialTransport / NetworkBridgeTransport / ReplayTransport。"""
from __future__ import annotations

import abc
import asyncio
import json
import threading
import time
from collections import deque
from pathlib import Path
from typing import Deque, List, Optional, Tuple

from .protocol import HostFrameParser

try:
    import serial
    import serial.tools.list_ports
except ImportError:  # pragma: no cover
    serial = None  # type: ignore

try:
    import websockets
except ImportError:  # pragma: no cover
    websockets = None  # type: ignore


def list_serial_ports() -> List[dict]:
    if serial is None:
        return []
    return [
        {"device": p.device, "description": p.description, "hwid": p.hwid}
        for p in serial.tools.list_ports.comports()
    ]


class Transport(abc.ABC):
    @abc.abstractmethod
    def open(self) -> None: ...

    @abc.abstractmethod
    def close(self) -> None: ...

    @abc.abstractmethod
    def read_frames(self) -> List[Tuple[str, object]]: ...

    @abc.abstractmethod
    def send_bytes(self, data: bytes) -> None: ...

    @property
    @abc.abstractmethod
    def is_open(self) -> bool: ...


class SerialTransport(Transport):
    def __init__(self, port: str, baudrate: int = 115200, timeout: float = 0.01) -> None:
        self.port = port
        self.baudrate = baudrate
        self.timeout = timeout
        self._ser: Optional[object] = None
        self._parser = HostFrameParser()

    def open(self) -> None:
        if serial is None:
            raise RuntimeError("pyserial not installed")
        self._ser = serial.Serial(self.port, self.baudrate, timeout=self.timeout, write_timeout=0.05)

    def close(self) -> None:
        if self._ser is not None:
            try:
                self._ser.close()  # type: ignore[attr-defined]
            finally:
                self._ser = None

    @property
    def is_open(self) -> bool:
        return self._ser is not None and bool(getattr(self._ser, "is_open", False))

    def read_frames(self) -> List[Tuple[str, object]]:
        if not self.is_open:
            return []
        try:
            waiting = getattr(self._ser, "in_waiting", 0)
            chunk = self._ser.read(max(1, waiting))  # type: ignore[attr-defined]
        except Exception:
            # USB CDC 拔出/被抢占时 pyserial 会抛 SerialException：关闭链路，由上层提示断开
            self.close()
            return []
        if not chunk:
            return []
        return self._parser.feed(chunk)

    def send_bytes(self, data: bytes) -> None:
        if self.is_open and data:
            try:
                self._ser.write(data)  # type: ignore[attr-defined]
            except Exception:
                self.close()


class NetworkBridgeTransport(Transport):
    """通过 WebSocket 连接到 Ubuntu 视觉小电脑运行的 bridge_agent.py。"""

    def __init__(self, ws_url: str) -> None:
        self.ws_url = ws_url
        self._rx_buf: Deque[bytes] = deque()
        self._tx_buf: Deque[bytes] = deque()
        self._parser = HostFrameParser()
        self._stop = threading.Event()
        self._thread: Optional[threading.Thread] = None
        self.state = "disconnected"

    def open(self) -> None:
        if websockets is None:
            raise RuntimeError("websockets not installed")
        self._stop.clear()
        self.state = "connecting"
        self._thread = threading.Thread(target=self._run_loop, daemon=True)
        self._thread.start()

    def close(self) -> None:
        self._stop.set()
        self.state = "disconnected"
        if self._thread is not None:
            self._thread.join(timeout=1.0)
            self._thread = None

    @property
    def is_open(self) -> bool:
        return self.state == "connected"

    def read_frames(self) -> List[Tuple[str, object]]:
        out: List[Tuple[str, object]] = []
        while self._rx_buf:
            out.extend(self._parser.feed(self._rx_buf.popleft()))
        return out

    def send_bytes(self, data: bytes) -> None:
        if data:
            self._tx_buf.append(data)

    def _run_loop(self) -> None:  # pragma: no cover
        asyncio.run(self._ws_main())

    async def _ws_main(self) -> None:  # pragma: no cover
        while not self._stop.is_set():
            try:
                async with websockets.connect(self.ws_url, proxy=None) as ws:
                    self.state = "connected"
                    while not self._stop.is_set():
                        while self._tx_buf:
                            await ws.send(self._tx_buf.popleft())
                        try:
                            msg = await asyncio.wait_for(ws.recv(), timeout=0.02)
                            if isinstance(msg, bytes):
                                self._rx_buf.append(msg)
                        except asyncio.TimeoutError:
                            pass
            except Exception:
                self.state = "disconnected"
                await asyncio.sleep(1.0)


class ReplayTransport(Transport):
    """读取 .bin 原始串口流或 .jsonl 录包文件进行离线回放。"""

    def __init__(self, file_path: str, speed: float = 1.0) -> None:
        self.file_path = Path(file_path)
        self.speed = max(0.1, float(speed))
        self._open = False
        self._parser = HostFrameParser()
        self._items: List[Tuple[float, bytes]] = []
        self._idx = 0
        self._t0 = 0.0

    def open(self) -> None:
        self._items.clear()
        self._idx = 0
        if not self.file_path.exists():
            raise FileNotFoundError(self.file_path)
        if self.file_path.suffix.lower() == ".bin":
            raw = self.file_path.read_bytes()
            self._items.append((0.0, raw))
        else:
            for line in self.file_path.read_text(encoding="utf-8").splitlines():
                if not line.strip():
                    continue
                rec = json.loads(line)
                t = float(rec.get("t", 0.0))
                raw = bytes.fromhex(rec["hex"])
                self._items.append((t, raw))
        self._t0 = time.monotonic()
        self._open = True

    def close(self) -> None:
        self._open = False

    @property
    def is_open(self) -> bool:
        return self._open

    def read_frames(self) -> List[Tuple[str, object]]:
        if not self._open or self._idx >= len(self._items):
            return []
        elapsed = (time.monotonic() - self._t0) * self.speed
        out: List[Tuple[str, object]] = []
        while self._idx < len(self._items) and self._items[self._idx][0] <= elapsed:
            out.extend(self._parser.feed(self._items[self._idx][1]))
            self._idx += 1
        return out

    def send_bytes(self, data: bytes) -> None:
        _ = data

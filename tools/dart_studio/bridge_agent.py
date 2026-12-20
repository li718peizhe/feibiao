"""Ubuntu 视觉小电脑透明桥接代理：将 /dev/ttyACM0 串口字节流转发到 WebSocket。

可选 --vision-pty <path>：独占打开物理串口，把视觉进程的 0xA5 帧与 DartStudio 的 0xAA 0x55 帧
用同一把写锁整帧原子写入物理串口。默认不启用，行为与旧版完全一致。
"""
from __future__ import annotations

import argparse
import asyncio
import os
import serial
import websockets

try:
    from .protocol import HostFrameParser, build_studio_frame
except ImportError:  # 作为脚本直接运行（python bridge_agent.py ...）
    from protocol import HostFrameParser, build_studio_frame


def split_vision_frames(parser: HostFrameParser, data: bytes) -> list:
    """把视觉侧字节流按 16 B 0xA5 帧切分，只返回完整且校验通过的帧；半包留在 parser 里。"""
    return [obj for kind, obj in parser.feed(data) if kind == "vision"]


def split_studio_frames(parser: HostFrameParser, data: bytes) -> list:
    """把 DartStudio 侧字节流按 0xAA 0x55 帧切分，返回重建后的完整帧字节；半包留在 parser 里。"""
    frames = []
    for kind, obj in parser.feed(data):
        if kind == "studio":
            frames.append(build_studio_frame(obj.msg_type, obj.seq, obj.payload))
    return frames


async def bridge_main(port: str, baudrate: int, host: str, ws_port: int, vision_pty: str = "") -> None:  # pragma: no cover
    ser = serial.Serial(port, baudrate, timeout=0.01)

    if not vision_pty:
        async def handler(ws):
            async def tx_loop():
                async for msg in ws:
                    if isinstance(msg, bytes):
                        ser.write(msg)

            async def rx_loop():
                while True:
                    try:
                        n = ser.in_waiting
                        data = ser.read(n) if n > 0 else b""
                    except (serial.SerialException, OSError) as exc:
                        print(f"[bridge] serial read error: {exc}; retry in 0.5s", flush=True)
                        await asyncio.sleep(0.5)
                        continue
                    if data:
                        await ws.send(data)
                    await asyncio.sleep(0.005)

            await asyncio.gather(tx_loop(), rx_loop())

        async with websockets.serve(handler, host, ws_port):
            print(f"DartStudio bridge listening on ws://{host}:{ws_port} -> {port}@{baudrate}")
            await asyncio.Future()
        return

    if os.name == "nt":
        ser.close()
        raise RuntimeError("--vision-pty 仅支持 Linux 小电脑（pty 模块不可用于 Windows）")

    import pty
    import tty

    master_fd, slave_fd = pty.openpty()
    tty.setraw(slave_fd)
    slave_name = os.ttyname(slave_fd)
    os.set_blocking(master_fd, False)
    if os.path.lexists(vision_pty):
        os.unlink(vision_pty)
    os.symlink(slave_name, vision_pty)
    os.chmod(slave_name, 0o666)
    print(f"DartStudio bridge listening on ws://{host}:{ws_port} -> {port}@{baudrate}; "
          f"vision pty {vision_pty} -> {slave_name}")
    write_lock = asyncio.Lock()
    clients = set()

    async def write_serial(frames: list) -> None:
        for frame in frames:
            async with write_lock:
                try:
                    ser.write(frame)
                except (serial.SerialException, OSError) as exc:
                    print(f"[bridge] serial write error: {exc}", flush=True)

    async def vision_rx_loop() -> None:
        parser = HostFrameParser()
        while True:
            try:
                data = os.read(master_fd, 4096)
            except (BlockingIOError, OSError):
                data = b""
            if data:
                await write_serial(split_vision_frames(parser, data))
            await asyncio.sleep(0.002)

    async def serial_rx_loop() -> None:
        while True:
            try:
                n = ser.in_waiting
                data = ser.read(n) if n > 0 else b""
            except (serial.SerialException, OSError) as exc:
                # CDC 口被抢占/拔出/瞬断时 pyserial 会抛 SerialException；不要拖崩桥接
                print(f"[bridge] serial read error: {exc}; retry in 0.5s", flush=True)
                await asyncio.sleep(0.5)
                continue
            if data:
                for ws in list(clients):
                    try:
                        await ws.send(data)
                    except Exception:
                        clients.discard(ws)
            await asyncio.sleep(0.005)

    async def handler(ws):
        clients.add(ws)
        parser = HostFrameParser()

        async def tx_loop():
            try:
                async for msg in ws:
                    if isinstance(msg, bytes):
                        await write_serial(split_studio_frames(parser, msg))
            finally:
                clients.discard(ws)

        await tx_loop()

    try:
        async with websockets.serve(handler, host, ws_port):
            await asyncio.gather(vision_rx_loop(), serial_rx_loop())
    finally:
        try:
            os.unlink(vision_pty)
        except OSError:
            pass
        for fd in (master_fd, slave_fd):
            try:
                os.close(fd)
            except OSError:
                pass
        ser.close()


def main() -> None:
    ap = argparse.ArgumentParser(description="DartStudio Ubuntu 串口-WebSocket 桥接代理")
    ap.add_argument("--port", default="/dev/ttyACM0")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--host", default="0.0.0.0")
    ap.add_argument("--ws-port", type=int, default=8766)
    ap.add_argument("--vision-pty", default="",
                    help="可选：独占物理串口，在此路径建 PTY 符号链接给视觉进程（帧级复接，默认关闭）")
    args = ap.parse_args()
    asyncio.run(bridge_main(args.port, args.baud, args.host, args.ws_port, args.vision_pty))


if __name__ == "__main__":
    main()

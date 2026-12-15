"""Ubuntu 视觉小电脑透明桥接代理：将 /dev/ttyACM0 串口字节流转发到 WebSocket。"""
from __future__ import annotations

import argparse
import asyncio
import serial
import websockets


async def bridge_main(port: str, baudrate: int, host: str, ws_port: int) -> None:  # pragma: no cover
    ser = serial.Serial(port, baudrate, timeout=0.01)

    async def handler(ws):
        async def tx_loop():
            async for msg in ws:
                if isinstance(msg, bytes):
                    ser.write(msg)

        async def rx_loop():
            while True:
                n = ser.in_waiting
                if n > 0:
                    data = ser.read(n)
                    if data:
                        await ws.send(data)
                await asyncio.sleep(0.005)

        await asyncio.gather(tx_loop(), rx_loop())

    async with websockets.serve(handler, host, ws_port):
        print(f"DartStudio bridge listening on ws://{host}:{ws_port} -> {port}@{baudrate}")
        await asyncio.Future()


def main() -> None:
    ap = argparse.ArgumentParser(description="DartStudio Ubuntu 串口-WebSocket 桥接代理")
    ap.add_argument("--port", default="/dev/ttyACM0")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--host", default="0.0.0.0")
    ap.add_argument("--ws-port", type=int, default=8766)
    args = ap.parse_args()
    asyncio.run(bridge_main(args.port, args.baud, args.host, args.ws_port))


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""台架自验：单进程同时收发，避免多进程抢同一个 CDC 口。

读线程收集固件文本行，主线程按 VisionPacket 灌 A5 帧。
用法:
  python3 vision_bench.py --seconds 10 --wave sweep
  python3 vision_bench.py --seconds 5 --state 0
  python3 vision_bench.py --seconds 3 --bad
"""

import argparse
import math
import re
import struct
import threading
import time

import serial

VISION_FMT = "<BBfBBIHH"
VISION_HEADER = 0xA5
VIS_RE = re.compile(r"Dart vis .*")


def crc16_modbus(data: bytes) -> int:
    crc = 0xFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc & 0xFFFF


def pack(state, yaw, direction, dist_mode, ts_ms, t_off, bad):
    raw = struct.pack(VISION_FMT, VISION_HEADER, state, yaw, direction,
                      dist_mode, ts_ms, t_off, 0)
    crc = crc16_modbus(raw[:14]) ^ (0xFFFF if bad else 0)
    return struct.pack(VISION_FMT, VISION_HEADER, state, yaw, direction,
                       dist_mode, ts_ms, t_off, crc)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default="/dev/ttyACM0")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--hz", type=float, default=30.0)
    ap.add_argument("--seconds", type=float, default=10.0)
    ap.add_argument("--state", type=int, default=1)
    ap.add_argument("--wave", default="sweep", choices=["sweep", "left", "right", "zero"])
    ap.add_argument("--amp", type=float, default=0.5)
    ap.add_argument("--period", type=float, default=4.0)
    ap.add_argument("--toff", type=int, default=30)
    ap.add_argument("--bad", action="store_true")
    ap.add_argument("--show", default="", help="额外打印匹配该正则的首末行")
    args = ap.parse_args()

    ser = serial.Serial(args.port, args.baud, timeout=0.02, write_timeout=0.05)
    time.sleep(1.0)  # 等 CDC 口稳定
    stop = threading.Event()
    lines = []

    def rx():
        buf = b""
        while not stop.is_set():
            try:
                chunk = ser.read(ser.in_waiting or 1)
            except Exception:
                break
            if not chunk:
                continue
            buf += chunk
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                s = line.decode("utf-8", "replace").strip()
                if s.startswith("Dart"):
                    lines.append(s)

    th = threading.Thread(target=rx, daemon=True)
    th.start()
    t0 = time.monotonic()
    n = 0
    while time.monotonic() - t0 < args.seconds:
        t = time.monotonic() - t0
        if args.wave == "sweep":
            yaw = args.amp * math.sin(2 * math.pi * t / args.period)
        elif args.wave == "left":
            yaw = abs(args.amp)
        elif args.wave == "right":
            yaw = -abs(args.amp)
        else:
            yaw = 0.0
        if args.state == 0:
            yaw, direction = 0.0, 0
        else:
            direction = 0 if abs(yaw) < 0.0012 else (1 if yaw > 0 else 2)
        ser.write(pack(args.state, yaw, direction, 0,
                       int(time.time() * 1000) & 0xFFFFFFFF, args.toff, args.bad))
        n += 1
        time.sleep(1.0 / args.hz)
    time.sleep(0.4)
    stop.set()
    th.join(timeout=1.0)
    ser.close()

    vis = [l for l in lines if VIS_RE.match(l)]
    print(f"sent={n} 文本行={len(lines)} vis行={len(vis)}")
    for l in vis[:2]:
        print("  ", l)
    if len(vis) > 2:
        print("   ...")
        for l in vis[-2:]:
            print("  ", l)
    if args.show:
        sel = [l for l in lines if re.search(args.show, l)]
        print(f"匹配 {args.show!r} 的行数={len(sel)}")
        for l in sel[:2]:
            print("  ", l)
        if len(sel) > 2:
            print("   ...")
            for l in sel[-2:]:
                print("  ", l)


if __name__ == "__main__":
    main()

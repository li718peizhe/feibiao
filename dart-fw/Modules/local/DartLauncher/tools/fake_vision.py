#!/usr/bin/env python3
"""假视觉：往 C 板 USB 串口（或 bridge_agent 的 --vision-pty）发 16 B 视觉 0xA5 帧，台架验证全链路。

帧格式见 plans/vision-protocol-v1.1.md（修订版）：
  0xA5 | state(u8) | yaw(f32 小端 rad) | direction(u8) | distance_mode(u8) |
  timestamp_ms(u32 小端) | t_offset(u16 小端) | CRC16-Modbus(u16 小端，前 14 字节)

用法（在 xrobot 目录下）：
    .venv\\Scripts\\python.exe dart-fw\\Modules\\local\\DartLauncher\\tools\\fake_vision.py --selftest
    ... --dry-run --wave fixed --yaw-deg 2.5 --count 2
    ... --port COM5 --wave sweep
    ... --port /tmp/ttyDartVision --wave toggle --send-mode always

按键：s 切有/无目标  [ / ] 步进 yaw  p 暂停（测 200 ms 离线）  e 注入坏 CRC  n 注入噪声  q 退出
"""
import argparse
import math
import random
import struct
import sys
import time

VISION_MAGIC = 0xA5
VISION_FRAME_SIZE = 16
YAW_ABS_LIMIT = math.pi + 1e-4
DIR_NAMES = ["正对", "左侧", "右侧"]
DIST_NAMES = ["正常", "近", "远"]
# 修订版协议文档的两个示例完整帧（示例 1 精确 2.5°、示例 1 字面 0.04363f、示例 2 无目标）。
EXAMPLE_1 = bytes.fromhex("A5 01 C2 B8 32 3D 01 00 00 12 34 56 64 00 9A 8A")
EXAMPLE_1_LITERAL = bytes.fromhex("A5 01 5F B5 32 3D 01 00 00 12 34 56 64 00 8F 74")
EXAMPLE_2 = bytes.fromhex("A5 00 00 00 00 00 00 00 00 12 34 56 00 00 58 87")
EXAMPLE_TS = 0x56341200


def crc16_modbus(data: bytes) -> int:
    crc = 0xFFFF
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 0x0001 else crc >> 1
    return crc & 0xFFFF


def direction_from_yaw(yaw_rad: float, deadband_deg: float = 2.0) -> int:
    deadband = math.radians(deadband_deg)
    if yaw_rad > deadband:
        return 1
    if yaw_rad < -deadband:
        return 2
    return 0


def build_vision_frame(state: int, yaw_rad: float, direction: int | None = None,
                       distance_mode: int = 0, timestamp_ms: int = 0,
                       t_offset_ms: int = 0) -> bytes:
    if direction is None:
        direction = direction_from_yaw(yaw_rad)
    body = b"\xA5" + struct.pack(
        "<BfBBLH", state & 0xFF, float(yaw_rad), direction & 0xFF, distance_mode & 0xFF,
        int(timestamp_ms) & 0xFFFFFFFF, int(t_offset_ms) & 0xFFFF,
    )
    if len(body) != VISION_FRAME_SIZE - 2:
        raise ValueError("帧体长度错误")
    return body + struct.pack("<H", crc16_modbus(body))


def parse_vision_frame(frame: bytes) -> dict:
    """校验整帧并返回字段；校验不过抛 ValueError。"""
    if len(frame) != VISION_FRAME_SIZE or frame[0] != VISION_MAGIC:
        raise ValueError("帧头或长度不对")
    if crc16_modbus(frame[:14]) != struct.unpack_from("<H", frame, 14)[0]:
        raise ValueError("CRC16 不对")
    state, yaw, direction, distance_mode, timestamp_ms, t_offset = struct.unpack_from(
        "<BfBBLH", frame, 1
    )
    if state > 1:
        raise ValueError("state 非法")
    if direction > 2 or distance_mode > 2:
        raise ValueError("direction/distance_mode 非法")
    if not math.isfinite(yaw) or abs(yaw) > YAW_ABS_LIMIT:
        raise ValueError("yaw 越界")
    return {
        "state": state, "yaw": yaw, "direction": direction, "distance_mode": distance_mode,
        "timestamp_ms": timestamp_ms, "t_offset": t_offset,
    }


class VisionParser:
    """逐字节滑窗接收器（与固件 HostFrameParser 对齐，含孤立 0xA5 提前重同步）。"""

    def __init__(self) -> None:
        self.buf = bytearray()
        self.ok = 0
        self.bad = 0

    def feed(self, data: bytes) -> list:
        frames = []
        self.buf.extend(data)
        while self.buf:
            if self.buf[0] != VISION_MAGIC:
                del self.buf[0]
                continue
            if len(self.buf) >= 2 and self.buf[1] > 1:
                del self.buf[0]
                continue
            if len(self.buf) < VISION_FRAME_SIZE:
                break
            frame = bytes(self.buf[:VISION_FRAME_SIZE])
            try:
                parsed = parse_vision_frame(frame)
            except ValueError:
                self.bad += 1
                del self.buf[0]
                continue
            del self.buf[:VISION_FRAME_SIZE]
            self.ok += 1
            frames.append((frame, parsed))
        return frames


class Generator:
    """生成随时间的视觉状态：固定 / 扫描（±yaw_deg 正弦）/ 翻转（±yaw_deg 交替）。"""

    def __init__(self, wave: str = "fixed", yaw_deg: float = 2.5, has_target: bool = True,
                 paused: bool = False, t_offset_ms: int = 20) -> None:
        self.wave = wave
        self.yaw_deg = yaw_deg
        self.has_target = has_target
        self.paused = paused
        self.t_offset_ms = t_offset_ms
        self.start = time.monotonic()

    def yaw_deg_at(self, t: float) -> float:
        if self.wave == "sweep":
            return self.yaw_deg * math.sin(2.0 * math.pi * t / 6.0)
        if self.wave == "toggle":
            return self.yaw_deg if int(t) % 2 == 0 else -self.yaw_deg
        return self.yaw_deg

    def step(self, yaw_step_deg: float, timestamp_ms: int | None = None) -> tuple:
        t = time.monotonic() - self.start
        yaw = math.radians(self.yaw_deg_at(t)) if self.has_target else 0.0
        state = 1 if self.has_target else 0
        ts = int(t * 1000.0) & 0xFFFFFFFF if timestamp_ms is None else timestamp_ms & 0xFFFFFFFF
        frame = build_vision_frame(state, yaw, None, 0, ts, self.t_offset_ms)
        return frame, parse_vision_frame(frame)


class DryPort:
    def write(self, data: bytes) -> None:
        print("TX", data.hex(" "))

    def close(self) -> None:
        pass


def open_port(name: str, baud: int):
    import serial

    class SerialPort:
        def __init__(self) -> None:
            self.port = serial.Serial(name, baud, bytesize=8, parity="N", stopbits=1, write_timeout=1)

        def write(self, data: bytes) -> None:
            self.port.write(data)

        def close(self) -> None:
            self.port.close()

    return SerialPort()


def describe(frame: bytes, parsed: dict) -> str:
    return ("%s | state=%d(%s) yaw=%+.4frad(%+.2f°) dir=%d(%s) dist=%d(%s) ts=%dms t_off=%dms" % (
        frame.hex(" ").upper(), parsed["state"], "有目标" if parsed["state"] else "无目标",
        parsed["yaw"], math.degrees(parsed["yaw"]), parsed["direction"], DIR_NAMES[parsed["direction"]],
        parsed["distance_mode"], DIST_NAMES[parsed["distance_mode"]],
        parsed["timestamp_ms"], parsed["t_offset"]))


class KeyReader:
    """Windows 用 msvcrt，Linux 用 termios + select，都非阻塞取单键。"""

    def __init__(self) -> None:
        self._msvcrt = None
        self._posix = False
        self._old = None
        try:
            import msvcrt
            self._msvcrt = msvcrt
        except ImportError:
            try:
                import termios
                import tty
                if sys.stdin.isatty():
                    self._old = termios.tcgetattr(sys.stdin.fileno())
                    tty.setcbreak(sys.stdin.fileno())
                    self._posix = True
            except Exception:
                self._posix = False

    def read(self) -> list:
        keys = []
        if self._msvcrt is not None:
            while self._msvcrt.kbhit():
                keys.append(self._msvcrt.getwch())
        elif self._posix:
            import select
            while select.select([sys.stdin], [], [], 0)[0]:
                ch = sys.stdin.read(1)
                if not ch:
                    break
                keys.append(ch)
        return keys

    def close(self) -> None:
        if self._posix and self._old is not None:
            import termios
            termios.tcsetattr(sys.stdin.fileno(), termios.TCSADRAIN, self._old)


HELP = "按键：s 切有/无目标  [ / ] 步进 yaw  p 暂停（测 200 ms 离线）  e 注入坏 CRC  n 注入噪声  q 退出"


def run(args) -> int:
    dry = args.dry_run
    t_offset = args.t_offset if args.t_offset is not None else (100 if dry else 20)
    yaw_deg = args.yaw_deg
    gen = Generator(args.wave, yaw_deg, True, False, t_offset)
    port = DryPort() if dry else open_port(args.port, args.baud)
    keys = None if dry else KeyReader()
    rng = random.Random()
    period = 1.0 / max(1.0, args.fps)
    next_tx = time.monotonic()
    sent = 0
    ts_base = EXAMPLE_TS if dry else None
    if not dry:
        print("假视觉已启动：串口 %s %d 8N1，模式 %s，波形 %s，%.1f FPS。" % (
            args.port, args.baud, args.send_mode, args.wave, args.fps))
        print(HELP)
    try:
        while True:
            now = time.monotonic()
            if keys is not None:
                for key in keys.read():
                    key = key.lower()
                    if key in ("q", "\x1b"):
                        return 0
                    if key == "s":
                        gen.has_target = not gen.has_target
                    elif key == "[":
                        yaw_deg = max(0.0, yaw_deg - 0.5)
                        gen.yaw_deg = yaw_deg
                    elif key == "]":
                        yaw_deg = min(180.0, yaw_deg + 0.5)
                        gen.yaw_deg = yaw_deg
                    elif key == "p":
                        gen.paused = not gen.paused
                    elif key == "e":
                        frame, _ = gen.step(0, ts_base)
                        broken = bytearray(frame)
                        broken[15] ^= 0x01
                        port.write(bytes(broken))
                        print("已注入坏 CRC 帧")
                    elif key == "n":
                        noise = bytes(rng.randrange(256) for _ in range(7))
                        port.write(noise)
                        print("已注入噪声", noise.hex(" "))
            if now >= next_tx:
                next_tx = now + period
                if gen.paused:
                    continue
                if args.send_mode == "detected" and not gen.has_target:
                    continue
                ts = None if ts_base is None else (ts_base + sent) & 0xFFFFFFFF
                frame, parsed = gen.step(0, ts)
                if args.inject_noise and rng.random() < 0.08:
                    broken = bytearray(frame)
                    broken[rng.randrange(1, 15)] ^= 1 << rng.randrange(8)
                    port.write(bytes(broken))
                elif args.inject_noise and rng.random() < 0.05:
                    port.write(bytes(rng.randrange(256) for _ in range(5)))
                port.write(frame)
                sent += 1
                if dry:
                    print("[%d] %s" % (sent - 1, describe(frame, parsed)))
                    if args.count and sent >= args.count:
                        break
                elif sent % max(1, int(args.fps)) == 0:
                    print("\r#%d %s    " % (sent, describe(frame, parsed)), end="", flush=True)
            if dry and args.count and sent >= args.count:
                break
            time.sleep(0.002 if not dry else 0.0)
    except KeyboardInterrupt:
        pass
    finally:
        if keys is not None:
            keys.close()
        port.close()
        if not dry:
            print()
    return 0


def selftest() -> int:
    failures = []

    def check(cond, label):
        if not cond:
            failures.append(label)

    # 1. 修订版示例字节与 CRC 复算一致。
    check(crc16_modbus(EXAMPLE_1[:14]) == 0x8A9A, "示例 1 CRC=0x8A9A")
    check(crc16_modbus(EXAMPLE_1_LITERAL[:14]) == 0x748F, "示例 1 字面 CRC=0x748F")
    check(crc16_modbus(EXAMPLE_2[:14]) == 0x8758, "示例 2 CRC=0x8758")
    p1 = parse_vision_frame(EXAMPLE_1)
    check(p1["state"] == 1 and abs(p1["yaw"] - 0.04363323) < 1e-6 and p1["direction"] == 1
          and p1["distance_mode"] == 0 and p1["timestamp_ms"] == 0x56341200 and p1["t_offset"] == 100,
          "示例 1 字段解析")
    check(build_vision_frame(1, 0.04363323, 1, 0, 0x56341200, 100) == EXAMPLE_1, "示例 1 编码往返")
    lit = parse_vision_frame(EXAMPLE_1_LITERAL)
    check(abs(lit["yaw"] - 0.04363) < 1e-6 and build_vision_frame(1, 0.04363, 1, 0, 0x56341200, 100) == EXAMPLE_1_LITERAL,
          "示例 1 字面 0.04363f 往返")
    p2 = parse_vision_frame(EXAMPLE_2)
    check(p2["state"] == 0 and p2["yaw"] == 0.0 and p2["direction"] == 0 and p2["t_offset"] == 0
          and build_vision_frame(0, 0.0, 0, 0, 0x56341200, 0) == EXAMPLE_2, "示例 2 往返")

    # 2. 任意 1 bit 翻转都必须拒收。
    for index in range(VISION_FRAME_SIZE):
        for bit in range(8):
            damaged = bytearray(EXAMPLE_1)
            damaged[index] ^= 1 << bit
            try:
                parse_vision_frame(bytes(damaged))
                check(False, "1 bit 损坏应拒收: 第 %d 字节 bit %d" % (index, bit))
            except ValueError:
                pass
    # 字段非法但 CRC 正确也必须拒收。
    bad_cases = [
        ("state=2", build_vision_frame(2, 0.0, 0, 0, 0, 0)),
        ("direction=3", build_vision_frame(1, 0.0, 3, 0, 0, 0)),
        ("distance=3", build_vision_frame(1, 0.0, 0, 3, 0, 0)),
        ("NaN", build_vision_frame(1, float("nan"), 0, 0, 0, 0)),
        ("Inf", build_vision_frame(1, float("inf"), 0, 0, 0, 0)),
        ("yaw=3.5", build_vision_frame(1, 3.5, 0, 0, 0, 0)),
    ]
    for label, frame in bad_cases:
        try:
            parse_vision_frame(frame)
            check(False, "字段非法应拒收: " + label)
        except ValueError:
            pass

    # 3. 滑窗接收：噪声、半包、粘包、孤立 0xA5 后紧跟短噪声、坏帧自恢复。
    parser = VisionParser()
    parsed = []
    junk = b"\x00\xFF\xA5\x7E\x12"
    for b in junk + EXAMPLE_1 + b"\xA5" + EXAMPLE_2 + EXAMPLE_1_LITERAL:
        parsed.extend(parser.feed(bytes([b])))
    check([p[0] for p in parsed] == [EXAMPLE_1, EXAMPLE_2, EXAMPLE_1_LITERAL],
          "滑窗逐字节：噪声/粘包/孤立 0xA5 后恢复")
    check(parser.ok == 3 and parser.bad == 0, "滑窗计数 ok=3 bad=0")

    broken = bytearray(EXAMPLE_1)
    broken[15] ^= 0x01
    parser = VisionParser()
    parsed = parser.feed(bytes(broken) + EXAMPLE_1[:7])
    check(parsed == [] and parser.bad == 1, "坏 CRC 帧拒收且计 bad")
    parsed = parser.feed(EXAMPLE_1[7:])
    check(len(parsed) == 1 and parsed[0][0] == EXAMPLE_1, "坏帧后紧跟合法帧可恢复")
    parser = VisionParser()
    parsed = parser.feed(EXAMPLE_1 + EXAMPLE_2)
    check(len(parsed) == 2, "两帧粘包一次解析")

    # 4. 波形生成与方向标注。
    gen = Generator("fixed", 2.5)
    frame, info = gen.step(0, 0x56341200)
    check(frame[0] == 0xA5 and info["direction"] == 1 and info["yaw"] > 0, "fixed 波形正 yaw 标左侧")
    frame2, info2 = Generator("fixed", 2.5).step(0, EXAMPLE_TS)
    # t_offset 默认 20，不影响 yaw/方向判定。
    check(info2["direction"] == 1 and info2["yaw"] > math.radians(2.4), "fixed 2.5deg 生成")
    sweep = Generator("sweep", 2.5)
    ys = [sweep.yaw_deg_at(t) for t in (0.0, 1.5, 3.0, 4.5)]
    check(abs(ys[0]) < 1e-9 and abs(ys[1] - 2.5) < 1e-6 and abs(ys[2]) < 1e-9 and abs(ys[3] + 2.5) < 1e-6,
          "sweep 波形 0→+2.5→0→-2.5")
    toggle = Generator("toggle", 2.5)
    check(toggle.yaw_deg_at(0.2) == 2.5 and toggle.yaw_deg_at(1.2) == -2.5, "toggle 波形交替")
    check(Generator("fixed", 2.5, has_target=False).step(0, 0)[1]["state"] == 0, "无目标 state=0")

    if failures:
        print("自检失败：")
        for label in failures:
            print("  -", label)
        return 1
    print("自检通过：示例帧/CRC、1 bit 损坏拒收、字段边界、滑窗噪声/半包/粘包、波形生成全部通过。")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="假视觉：往 C 板串口/视觉 PTY 发 16 B 视觉 0xA5 帧")
    parser.add_argument("--port", help="串口或 PTY 路径，比如 COM5 或 /tmp/ttyDartVision")
    parser.add_argument("--baud", type=int, default=115200)
    parser.add_argument("--fps", type=float, default=30.0, help="发送帧率，默认 30")
    parser.add_argument("--send-mode", choices=["always", "detected"], default="always",
                        help="always 无目标也发心跳（推荐）；detected 仅检测到目标才发")
    parser.add_argument("--wave", choices=["fixed", "sweep", "toggle"], default="fixed")
    parser.add_argument("--yaw-deg", type=float, default=2.5, help="yaw 角度（度），默认 2.5")
    parser.add_argument("--t-offset", type=int, default=None,
                        help="t_offset 毫秒；默认 dry-run 100（对齐示例 1），串口 20")
    parser.add_argument("--inject-noise", action="store_true", help="随机注入噪声/坏 CRC 帧")
    parser.add_argument("--count", type=int, default=0, help="dry-run 打印帧数，0 不限")
    parser.add_argument("--dry-run", action="store_true", help="不开串口，只打印 16 B hex 与字段")
    parser.add_argument("--selftest", action="store_true", help="不接板子，自检帧格式与滑窗")
    args = parser.parse_args()
    if args.selftest:
        return selftest()
    if not args.dry_run and not args.port:
        parser.error("要给 --port（比如 COM5），或者用 --dry-run / --selftest")
    if args.fps <= 0:
        parser.error("--fps 必须大于 0")
    try:
        return run(args)
    except OSError as error:
        print("串口出错：%s" % error)
        return 2


if __name__ == "__main__":
    sys.exit(main())

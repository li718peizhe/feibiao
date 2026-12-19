"""DartStudio v1 二进制协议编解码与 0xAA55/0xA5 滑窗解析器（与固件 host_protocol.hpp/.cpp 对齐）。"""
from __future__ import annotations

import math
import struct
from dataclasses import dataclass
from enum import IntEnum
from typing import List, Tuple

STUDIO_MAGIC = b"\xAA\x55"
STUDIO_VERSION = 0x01
VISION_MAGIC = 0xA5
VISION_FRAME_SIZE = 16
VISION_STATE_NONE = 0
VISION_STATE_TARGET = 1
VISION_DIRECTION_CENTER = 0
VISION_DIRECTION_LEFT = 1
VISION_DIRECTION_RIGHT = 2
VISION_DIRECTION_NAMES = {0: "正对", 1: "左侧", 2: "右侧"}
VISION_DISTANCE_NAMES = {0: "正常", 1: "近", 2: "远"}
VISION_YAW_ABS_LIMIT = 3.141592653589793 + 1e-4
VISION_TIMEOUT_MS = 200
STUDIO_HEADER_SIZE = 6
STUDIO_MAX_PAYLOAD = 112
STUDIO_MAX_FRAME = STUDIO_HEADER_SIZE + STUDIO_MAX_PAYLOAD + 2


class MsgType(IntEnum):
    HELLO_HEARTBEAT = 0x01
    HELLO_ACK = 0x02
    TELEMETRY_FAST = 0x10
    TELEMETRY_EVENT = 0x11
    TELEMETRY_VISION = 0x12
    PARAM_LIST = 0x20
    PARAM_GET = 0x21
    PARAM_SET = 0x22
    PARAM_ACK = 0x23
    PARAM_RESET = 0x24
    PARAM_INFO = 0x25
    RS485_CFG_READ = 0x30
    RS485_CFG_WRITE = 0x31
    RS485_CFG_STATUS = 0x32
    RS485_BAUD_MIGRATE = 0x33
    ACTUATOR_CMD = 0x40
    ACTUATOR_ACK = 0x41
    ACTUATOR_RELEASE_ALL = 0x42


class ActuatorTarget(IntEnum):
    ARM6020 = 1
    LOCK_SERVO = 2
    CRANK_SERVO = 3


class ActuatorOp(IntEnum):
    RELEASE = 0
    SET_TARGET = 1
    STOP_NOW = 2


class ActuatorStatus(IntEnum):
    OK = 0
    NOT_INSTALLED = 1
    FORBIDDEN_MODE = 2
    OUT_OF_RANGE = 3
    SAFETY_BLOCKED = 4
    PREEMPTED_BY_REMOTE = 5


class ParamAckStatus(IntEnum):
    OK = 0
    CLAMPED = 1
    UNKNOWN_PARAM = 2
    FORBIDDEN_STATE = 3
    INVALID_VALUE = 4
    SCHEMA_OR_CRC_ERROR = 5


ACK_STATUS_NAMES = {
    ParamAckStatus.OK: "OK",
    ParamAckStatus.CLAMPED: "CLAMPED",
    ParamAckStatus.UNKNOWN_PARAM: "UNKNOWN_PARAM",
    ParamAckStatus.FORBIDDEN_STATE: "FORBIDDEN_STATE",
    ParamAckStatus.INVALID_VALUE: "INVALID_VALUE",
    ParamAckStatus.SCHEMA_OR_CRC_ERROR: "SCHEMA_OR_CRC_ERROR",
}


class Rs485CfgStatusCode(IntEnum):
    OK = 0
    BUSY = 1
    FORBIDDEN_STATE = 2
    INVALID_ARG = 3
    NEED_POWER_CYCLE = 4
    PARTIAL_FAIL = 5
    READ_VERIFY_FAIL = 6


RS485_CFG_STATUS_NAMES = {
    Rs485CfgStatusCode.OK: "OK",
    Rs485CfgStatusCode.BUSY: "BUSY",
    Rs485CfgStatusCode.FORBIDDEN_STATE: "FORBIDDEN_STATE",
    Rs485CfgStatusCode.INVALID_ARG: "INVALID_ARG",
    Rs485CfgStatusCode.NEED_POWER_CYCLE: "NEED_POWER_CYCLE",
    Rs485CfgStatusCode.PARTIAL_FAIL: "PARTIAL_FAIL",
    Rs485CfgStatusCode.READ_VERIFY_FAIL: "READ_VERIFY_FAIL",
}

RS485_BAUD_RATES = {
    0: 4800,
    1: 9600,
    2: 19200,
    3: 38400,
    4: 57600,
    5: 115200,
}


def modbus_crc16(data: bytes) -> int:
    crc = 0xFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            if crc & 1:
                crc = (crc >> 1) ^ 0xA001
            else:
                crc >>= 1
    return crc & 0xFFFF


def build_studio_frame(msg_type: int, seq: int, payload: bytes = b"") -> bytes:
    if len(payload) > STUDIO_MAX_PAYLOAD:
        raise ValueError(f"payload too large: {len(payload)}")
    header = struct.pack(
        "<2sBBBB", STUDIO_MAGIC, STUDIO_VERSION, msg_type & 0xFF, seq & 0xFF, len(payload)
    )
    body = header + payload
    crc = modbus_crc16(body)
    return body + struct.pack("<H", crc)


def encode_hello_heartbeat(telem_hz: int = 50, mute_text: bool = True) -> bytes:
    flags = 0x01 if mute_text else 0x00
    return struct.pack("<BB", telem_hz & 0xFF, flags)


def encode_param_get(param_id: int) -> bytes:
    return struct.pack("<H", param_id)


def encode_param_set(param_id: int, value: float) -> bytes:
    return struct.pack("<Hf", param_id, float(value))


def encode_rs485_cfg_write(
    flags: int, ad_speed: int = 2, filter_val: int = 1, zero_track: int = 0
) -> bytes:
    return struct.pack(
        "<BBBB", flags & 0xFF, ad_speed & 0xFF, filter_val & 0xFF, zero_track & 0xFF
    )


def encode_rs485_baud_migrate(target_baud_code: int) -> bytes:
    return struct.pack("<B", target_baud_code & 0xFF)


def encode_actuator_cmd(target: int, op: int, value: float = 0.0, speed: float = 0.0) -> bytes:
    return struct.pack("<BBff", target & 0xFF, op & 0xFF, float(value), float(speed))


def encode_actuator_release_all() -> bytes:
    return b""


@dataclass
class StudioFrame:
    msg_type: int
    seq: int
    payload: bytes


@dataclass
class HelloAck:
    proto_ver: int
    installed_mask: int
    telem_hz: int
    param_schema_hash: int


@dataclass
class TelemetryFast:
    timestamp_ms: int
    mode: int
    fault: int
    step_id: int
    latch_state: int
    homed_mask: int
    online_mask: int
    safety_flags: int
    slider_l_pos: float
    slider_r_pos: float
    slider_l_vel: float
    slider_r_vel: float
    slider_l_cmd: int
    slider_r_cmd: int
    pitch_target: float
    pitch_pos: float
    pitch_vel: float
    pitch_cmd: int
    yaw_target: float
    yaw_pos: float
    yaw_vel: float
    yaw_cmd: int
    yaw_dual_stage: int
    yaw_dual_fault: int
    arm_pos: float
    arm_cmd: int
    arm_temp: int
    rs485_l_raw: int
    rs485_r_raw: int
    rs485_l_force_n: float
    rs485_r_force_n: float
    rc_left_x: float
    rc_right_y: float
    rc_wheel: float
    rc_switches: int
    tick_avg_us: int
    tick_max_us: int
    late_wakes: int
    lock_pulse_us: int = 0
    crank_pulse_us: int = 0
    arm_target_rad: float = 0.0
    arm_raw: int = 0
    actuator_lease_mask: int = 0
    actuator_flags: int = 0


@dataclass
class TelemetryEvent:
    timestamp_ms: int
    darts_remaining: int
    ref_stage: int
    ref_stage_rem: int
    ref_launch_time: int
    ref_target: int
    ref_hits: int
    shot_number: int
    shot_pitch_mm: int
    shot_hold_i: int
    shot_check_i: int
    rx_frames: int
    rx_crc_errors: int
    tx_drops: int
    step_name: str


@dataclass
class VisionFrame:
    state: int
    yaw_rad: float
    direction: int
    distance_mode: int
    timestamp_ms: int
    t_offset_ms: int


@dataclass
class TelemetryVision:
    board_ms: int
    yaw_rad: float
    vision_ts_ms: int
    t_offset_ms: int
    age_ms: int
    rx_ok: int
    rx_invalid: int
    rx_crc_errors: int
    flags: int
    state: int
    direction: int
    distance_mode: int

    @property
    def online(self) -> bool:
        return (self.flags & 0x01) != 0

    @property
    def ever_seen(self) -> bool:
        return (self.flags & 0x02) != 0

    @property
    def has_target(self) -> bool:
        return (self.flags & 0x04) != 0

    @property
    def dir_sign_mismatch(self) -> bool:
        return (self.flags & 0x08) != 0


@dataclass
class ParamInfo:
    index: int
    total: int
    param_id: int
    clamp_on_oob: bool
    min_val: float
    max_val: float
    default_val: float
    current_val: float
    name: str


@dataclass
class ParamAck:
    param_id: int
    actual_value: float
    status: ParamAckStatus


@dataclass
class ActuatorAck:
    req_seq: int
    target: int
    op: int
    status: ActuatorStatus
    applied_value: float
    flags: int


@dataclass
class Rs485StationSnapshot:
    online: bool
    addr: int
    baud_code: int
    decimal_point: int
    filter: int
    ad_speed: int
    zero_track: int
    value_type: int
    raw: int
    reserved: int = 0


@dataclass
class Rs485CfgStatus:
    status: Rs485CfgStatusCode
    active_baud_code: int
    op_type: int
    flags: int
    right: Rs485StationSnapshot
    left: Rs485StationSnapshot

    @property
    def mixed_baud(self) -> bool:
        return (self.flags & 0x01) != 0


_TELEMETRY_FAST_FMT = "<IBBBBBB H ffff hh fff h fff h BB f h b ii hh bbbB HHH".replace(" ", "")
_TELEMETRY_EVENT_FMT = "<IBbHHBB Hhhh HHH 24s".replace(" ", "")


def decode_hello_ack(payload: bytes) -> HelloAck:
    ver, mask, hz, schema = struct.unpack("<BBHI", payload[:8])
    return HelloAck(ver, mask, hz, schema)


def decode_telemetry_fast(payload: bytes) -> TelemetryFast:
    if len(payload) < 91:
        raise ValueError("telemetry payload too short")
    vals = struct.unpack(_TELEMETRY_FAST_FMT, payload[:91])
    extra = struct.unpack("<HHfHBB", payload[91:103]) if len(payload) >= 103 else (0, 0, 0.0, 0, 0, 0)
    return TelemetryFast(
        timestamp_ms=vals[0],
        mode=vals[1],
        fault=vals[2],
        step_id=vals[3],
        latch_state=vals[4],
        homed_mask=vals[5],
        online_mask=vals[6],
        safety_flags=vals[7],
        slider_l_pos=vals[8],
        slider_r_pos=vals[9],
        slider_l_vel=vals[10],
        slider_r_vel=vals[11],
        slider_l_cmd=vals[12],
        slider_r_cmd=vals[13],
        pitch_target=vals[14],
        pitch_pos=vals[15],
        pitch_vel=vals[16],
        pitch_cmd=vals[17],
        yaw_target=vals[18],
        yaw_pos=vals[19],
        yaw_vel=vals[20],
        yaw_cmd=vals[21],
        yaw_dual_stage=vals[22],
        yaw_dual_fault=vals[23],
        arm_pos=vals[24],
        arm_cmd=vals[25],
        arm_temp=vals[26],
        rs485_l_raw=vals[27],
        rs485_r_raw=vals[28],
        rs485_l_force_n=vals[29] / 10.0,
        rs485_r_force_n=vals[30] / 10.0,
        rc_left_x=vals[31] / 100.0,
        rc_right_y=vals[32] / 100.0,
        rc_wheel=vals[33] / 100.0,
        rc_switches=vals[34],
        tick_avg_us=vals[35],
        tick_max_us=vals[36],
        late_wakes=vals[37],
        lock_pulse_us=extra[0], crank_pulse_us=extra[1], arm_target_rad=extra[2],
        arm_raw=extra[3], actuator_lease_mask=extra[4], actuator_flags=extra[5],
    )


def decode_actuator_ack(payload: bytes) -> ActuatorAck:
    if len(payload) < 10:
        raise ValueError("actuator ack payload too short")
    req_seq, target, op, status, value, flags = struct.unpack("<BBBBfH", payload[:10])
    return ActuatorAck(req_seq, target, op, ActuatorStatus(status), value, flags)


def decode_telemetry_event(payload: bytes) -> TelemetryEvent:
    vals = struct.unpack(_TELEMETRY_EVENT_FMT, payload[:50])
    step_name = vals[14].split(b"\x00", 1)[0].decode("utf-8", errors="replace")
    return TelemetryEvent(
        timestamp_ms=vals[0],
        darts_remaining=vals[1],
        ref_stage=vals[2],
        ref_stage_rem=vals[3],
        ref_launch_time=vals[4],
        ref_target=vals[5],
        ref_hits=vals[6],
        shot_number=vals[7],
        shot_pitch_mm=vals[8],
        shot_hold_i=vals[9],
        shot_check_i=vals[10],
        rx_frames=vals[11],
        rx_crc_errors=vals[12],
        tx_drops=vals[13],
        step_name=step_name,
    )


_TELEMETRY_VISION_FMT = "<IfIHHHHHBBBB"


def build_vision_frame(
    state: int = 0,
    yaw_rad: float = 0.0,
    direction: int = 0,
    distance_mode: int = 0,
    timestamp_ms: int = 0,
    t_offset_ms: int = 0,
) -> bytes:
    if state not in (0, 1):
        raise ValueError(f"invalid vision state: {state}")
    if direction not in (0, 1, 2):
        raise ValueError(f"invalid vision direction: {direction}")
    if distance_mode not in (0, 1, 2):
        raise ValueError(f"invalid vision distance_mode: {distance_mode}")
    if not math.isfinite(yaw_rad) or abs(yaw_rad) > VISION_YAW_ABS_LIMIT:
        raise ValueError(f"invalid vision yaw: {yaw_rad}")
    body = struct.pack(
        "<BBfBBLH",
        VISION_MAGIC,
        state,
        float(yaw_rad),
        direction,
        distance_mode,
        int(timestamp_ms) & 0xFFFFFFFF,
        int(t_offset_ms) & 0xFFFF,
    )
    if len(body) != VISION_FRAME_SIZE - 2:
        raise ValueError("vision frame body must be 14 bytes")
    return body + struct.pack("<H", modbus_crc16(body))


def decode_vision_frame(raw: bytes) -> VisionFrame:
    if len(raw) != VISION_FRAME_SIZE:
        raise ValueError("vision frame must be 16 bytes")
    if raw[0] != VISION_MAGIC:
        raise ValueError("vision frame header mismatch")
    expected = modbus_crc16(raw[: VISION_FRAME_SIZE - 2])
    actual = struct.unpack_from("<H", raw, VISION_FRAME_SIZE - 2)[0]
    if expected != actual:
        raise ValueError("vision frame crc mismatch")
    state, yaw_rad, direction, distance_mode, timestamp_ms, t_offset_ms = struct.unpack_from(
        "<BfBBLH", raw, 1
    )
    if state not in (0, 1):
        raise ValueError("vision frame state out of range")
    if direction not in (0, 1, 2) or distance_mode not in (0, 1, 2):
        raise ValueError("vision frame direction/distance_mode out of range")
    if not math.isfinite(yaw_rad) or abs(yaw_rad) > VISION_YAW_ABS_LIMIT:
        raise ValueError("vision frame yaw out of range")
    return VisionFrame(state, yaw_rad, direction, distance_mode, timestamp_ms, t_offset_ms)


def decode_telemetry_vision(payload: bytes) -> TelemetryVision:
    if len(payload) < 26:
        raise ValueError("telemetry vision payload too short")
    vals = struct.unpack(_TELEMETRY_VISION_FMT, payload[:26])
    return TelemetryVision(
        board_ms=vals[0],
        yaw_rad=vals[1],
        vision_ts_ms=vals[2],
        t_offset_ms=vals[3],
        age_ms=vals[4],
        rx_ok=vals[5],
        rx_invalid=vals[6],
        rx_crc_errors=vals[7],
        flags=vals[8],
        state=vals[9],
        direction=vals[10],
        distance_mode=vals[11],
    )


def decode_param_info(payload: bytes) -> ParamInfo:
    idx, total, pid, clamp, _res, mn, mx, df, cur, raw_name = struct.unpack(
        "<BBHBBffff24s", payload[:46]
    )
    name = raw_name.split(b"\x00", 1)[0].decode("utf-8", errors="replace")
    return ParamInfo(idx, total, pid, bool(clamp), mn, mx, df, cur, name)


def decode_param_ack(payload: bytes) -> ParamAck:
    pid, val, st = struct.unpack("<HfB", payload[:7])
    return ParamAck(pid, val, ParamAckStatus(st))


def decode_rs485_cfg_status(payload: bytes) -> Rs485CfgStatus:
    vals = struct.unpack("<4B 8BiH 8BiH", payload[:32])
    right = Rs485StationSnapshot(
        online=bool(vals[4]),
        addr=vals[5],
        baud_code=vals[6],
        decimal_point=vals[7],
        filter=vals[8],
        ad_speed=vals[9],
        zero_track=vals[10],
        value_type=vals[11],
        raw=vals[12],
        reserved=vals[13],
    )
    left = Rs485StationSnapshot(
        online=bool(vals[14]),
        addr=vals[15],
        baud_code=vals[16],
        decimal_point=vals[17],
        filter=vals[18],
        ad_speed=vals[19],
        zero_track=vals[20],
        value_type=vals[21],
        raw=vals[22],
        reserved=vals[23],
    )
    return Rs485CfgStatus(
        status=Rs485CfgStatusCode(vals[0]),
        active_baud_code=vals[1],
        op_type=vals[2],
        flags=vals[3],
        right=right,
        left=left,
    )


class HostFrameParser:
    """单口滑窗解析器：同时识别 0xAA 0x55 Studio 帧与 0xA5 16B 视觉帧。"""

    def __init__(self) -> None:
        self._buf = bytearray()
        self.studio_frames = 0
        self.vision_frames = 0
        self.crc_errors = 0

    def feed(self, data: bytes) -> List[Tuple[str, object]]:
        out: List[Tuple[str, object]] = []
        self._buf.extend(data)
        while self._buf:
            first = self._buf[0]
            if first == VISION_MAGIC:
                if len(self._buf) >= 2 and self._buf[1] > 1:
                    del self._buf[0]
                    continue
                if len(self._buf) < VISION_FRAME_SIZE:
                    break
                frame = bytes(self._buf[:VISION_FRAME_SIZE])
                expected = modbus_crc16(frame[:-2])
                actual = struct.unpack_from("<H", frame, VISION_FRAME_SIZE - 2)[0]
                if expected == actual:
                    del self._buf[:VISION_FRAME_SIZE]
                    self.vision_frames += 1
                    out.append(("vision", frame))
                else:
                    self.crc_errors += 1
                    del self._buf[0]
                continue

            if first == STUDIO_MAGIC[0]:
                if len(self._buf) < 2:
                    break
                if self._buf[1] != STUDIO_MAGIC[1]:
                    del self._buf[0]
                    continue
                if len(self._buf) < STUDIO_HEADER_SIZE:
                    break
                ver = self._buf[2]
                msg_type = self._buf[3]
                seq = self._buf[4]
                length = self._buf[5]
                if ver != STUDIO_VERSION or length > STUDIO_MAX_PAYLOAD:
                    self.crc_errors += 1
                    del self._buf[0]
                    continue
                total = STUDIO_HEADER_SIZE + length + 2
                if len(self._buf) < total:
                    break
                frame = bytes(self._buf[:total])
                expected = modbus_crc16(frame[:-2])
                actual = struct.unpack_from("<H", frame, total - 2)[0]
                if expected == actual:
                    del self._buf[:total]
                    self.studio_frames += 1
                    out.append(("studio", StudioFrame(msg_type, seq, frame[STUDIO_HEADER_SIZE:-2])))
                else:
                    self.crc_errors += 1
                    del self._buf[0]
                continue

            del self._buf[0]
        return out

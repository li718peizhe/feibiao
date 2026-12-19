"""DartStudio 协议与解复用单元测试。"""
import json
import os
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))

from tools.dart_studio.protocol import (  # noqa: E402
    HostFrameParser,
    MsgType,
    ParamAckStatus,
    ParamInfo,
    Rs485CfgStatusCode,
    build_studio_frame,
    build_vision_frame,
    decode_hello_ack,
    decode_param_ack,
    decode_param_info,
    decode_rs485_cfg_status,
    decode_telemetry_event,
    decode_telemetry_fast,
    decode_telemetry_vision,
    decode_vision_frame,
    encode_hello_heartbeat,
    encode_param_set,
    encode_rs485_baud_migrate,
    encode_rs485_cfg_write,
    modbus_crc16,
)
from tools.dart_studio.server import generate_dart_params_diff  # noqa: E402
from tools.dart_studio.transport import ReplayTransport  # noqa: E402


class TestProtocol(unittest.TestCase):
    def test_actuator_protocol_and_telemetry_v1_ext(self):
        from tools.dart_studio.protocol import encode_actuator_cmd, decode_actuator_ack
        command = encode_actuator_cmd(3, 1, 1500, 200)
        self.assertEqual(command, struct.pack('<BBff', 3, 1, 1500, 200))
        raw_ack = struct.pack('<BBBBfH', 9, 3, 1, 0, 1500, 12)
        ack = decode_actuator_ack(raw_ack)
        self.assertEqual((ack.req_seq, ack.flags), (9, 12))
        for kind, payload in ((MsgType.ACTUATOR_CMD, command), (MsgType.ACTUATOR_ACK, raw_ack), (MsgType.ACTUATOR_RELEASE_ALL, b'')):
            frame = HostFrameParser().feed(build_studio_frame(kind, 9, payload))[0][1]
            self.assertEqual((frame.msg_type, frame.payload), (kind, payload))
        for length in (91, 92, 102):
            old = decode_telemetry_fast(bytes(length))
            self.assertEqual((old.arm_raw, old.actuator_flags), (0, 0))
        new = decode_telemetry_fast(bytes(91) + struct.pack('<HHfHBB', 1500, 2150, 0.25, 8191, 5, 1))
        self.assertEqual((new.lock_pulse_us, new.crank_pulse_us, new.arm_raw, new.actuator_lease_mask, new.actuator_flags), (1500, 2150, 8191, 5, 1))
        self.assertAlmostEqual(new.arm_target_rad, 0.25)

    def test_crc16_known_modbus(self) -> None:
        # 标准 Modbus 测试向量: 01 03 00 00 00 0A -> C5 CD (小端 CD C5, uint16=0xCDC5)
        self.assertEqual(modbus_crc16(b"\x01\x03\x00\x00\x00\x0A"), 0xCDC5)
        # 4g 张力计读数请求向量: 01 03 00 02 00 02 -> 65 CB (uint16=0xCB65)
        self.assertEqual(modbus_crc16(b"\x01\x03\x00\x02\x00\x02"), 0xCB65)

    def test_parser_coalesced_half_and_noise(self) -> None:
        f1 = build_studio_frame(MsgType.HELLO_HEARTBEAT, 3, encode_hello_heartbeat(50, True))
        f2 = build_studio_frame(MsgType.PARAM_SET, 4, encode_param_set(10, 0.125))
        vis_body = b"\xA5" + bytes(range(13))
        vis = vis_body + struct.pack("<H", modbus_crc16(vis_body))

        bad_f1 = bytearray(f1)
        bad_f1[-1] ^= 0xFF
        stream = b"\xAA\x12\x00" + bytes(bad_f1) + f1 + vis + f2

        parser = HostFrameParser()
        parsed = []
        # 逐字节喂入验证半包处理
        for b in stream:
            parsed.extend(parser.feed(bytes([b])))

        self.assertEqual(len(parsed), 3)
        self.assertEqual(parsed[0][0], "studio")
        self.assertEqual(parsed[0][1].msg_type, MsgType.HELLO_HEARTBEAT)
        self.assertEqual(parsed[1][0], "vision")
        self.assertEqual(parsed[1][1], vis)
        self.assertEqual(parsed[2][0], "studio")
        self.assertEqual(parsed[2][1].msg_type, MsgType.PARAM_SET)
        self.assertGreaterEqual(parser.crc_errors, 1)

    def test_decode_payloads(self) -> None:
        ack_raw = struct.pack("<BBHI", 1, 0b111, 50, 0x12345678)
        ack = decode_hello_ack(ack_raw)
        self.assertEqual(ack.proto_ver, 1)
        self.assertEqual(ack.telem_hz, 50)
        self.assertEqual(ack.param_schema_hash, 0x12345678)

        fast_raw = struct.pack(
            "<IBBBBBB H ffff hh fff h fff h BB f h b ii hh bbbB HHH".replace(" ", ""),
            1000, 1, 0, 2, 1, 0b111, 0b111, 0x0001,
            0.35, 0.35, 0.0, 0.0, 1200, 1200,
            0.05, 0.05, 0.0, 300,
            0.0, 1.5, 0.0, 100, 0, 0,
            0.0, 0, 25,
            80, 75, 1750, 1650,
            50, -25, 0, 0x05,
            120, 240, 1,
        )
        self.assertEqual(len(fast_raw), 91)
        tf = decode_telemetry_fast(fast_raw)
        self.assertAlmostEqual(tf.slider_l_pos, 0.35, places=4)
        self.assertAlmostEqual(tf.rs485_l_force_n, 175.0, places=2)
        self.assertEqual(tf.tick_avg_us, 120)
        self.assertEqual(tf.late_wakes, 1)

        evt_raw = struct.pack(
            "<IBbHHBB Hhhh HHH 24s".replace(" ", ""),
            2000, 3, 4, 120, 100, 1, 2, 1, 50, 900, 800, 10, 0, 0,
            "空闲".encode("utf-8").ljust(24, b"\x00")[:24],
        )
        evt = decode_telemetry_event(evt_raw)
        self.assertEqual(evt.darts_remaining, 3)
        self.assertEqual(evt.step_name, "空闲")

        pinfo = decode_param_info(
            struct.pack("<BBHBBffff24s", 0, 36, 10, 0, 0, 0.005, 1.0, 0.06, 0.12, b"kYawPos.kp")
        )
        self.assertEqual(pinfo.name, "kYawPos.kp")
        self.assertAlmostEqual(pinfo.current_val, 0.12, places=4)

        pack = decode_param_ack(struct.pack("<HfB", 10, 0.12, ParamAckStatus.OK))
        self.assertEqual(pack.status, ParamAckStatus.OK)

    def test_replay_and_export_diff(self) -> None:
        frame = build_studio_frame(MsgType.HELLO_HEARTBEAT, 1, encode_hello_heartbeat(50, True))
        with tempfile.NamedTemporaryFile("w", suffix=".jsonl", delete=False, encoding="utf-8") as fp:
            fp.write(json.dumps({"t": 0.0, "hex": frame.hex()}) + "\n")
            tmp_path = fp.name
        try:
            rt = ReplayTransport(tmp_path, speed=1.0)
            rt.open()
            frames = rt.read_frames()
            rt.close()
            self.assertEqual(len(frames), 1)
            self.assertEqual(frames[0][0], "studio")
        finally:
            os.remove(tmp_path)

        diff = generate_dart_params_diff({
            10: ParamInfo(0, 36, 10, False, 0.005, 1.0, 0.06, 0.12, "kYawPos.kp")
        })
        self.assertIn("kYawPos.kp: 0.06 -> 0.12", diff)

    def test_rs485_cfg_protocol_0x30_to_0x33(self) -> None:
        f_read = build_studio_frame(MsgType.RS485_CFG_READ, 1, b"")
        f_write = build_studio_frame(
            MsgType.RS485_CFG_WRITE, 2, encode_rs485_cfg_write(0x07, 2, 1, 0)
        )
        f_mig = build_studio_frame(
            MsgType.RS485_BAUD_MIGRATE, 3, encode_rs485_baud_migrate(5)
        )
        st_payload = struct.pack(
            "<4B 8BiH 8BiH",
            Rs485CfgStatusCode.PARTIAL_FAIL, 5, MsgType.RS485_BAUD_MIGRATE, 0x01,
            1, 1, 5, 0, 1, 2, 0, 0, -123, 0,
            1, 2, 1, 0, 2, 0, 0, 0, 456, 0,
        )
        self.assertEqual(len(st_payload), 32)
        f_status = build_studio_frame(MsgType.RS485_CFG_STATUS, 4, st_payload)

        parser = HostFrameParser()
        parsed = parser.feed(f_read + f_write + f_mig + f_status)
        self.assertEqual(len(parsed), 4)
        self.assertEqual(parsed[0][1].msg_type, MsgType.RS485_CFG_READ)
        self.assertEqual(parsed[1][1].payload, b"\x07\x02\x01\x00")
        self.assertEqual(parsed[2][1].payload, b"\x05")

        st = decode_rs485_cfg_status(parsed[3][1].payload)
        self.assertEqual(st.status, Rs485CfgStatusCode.PARTIAL_FAIL)
        self.assertEqual(st.active_baud_code, 5)
        self.assertTrue(st.mixed_baud)
        self.assertTrue(st.right.online)
        self.assertEqual(st.right.addr, 1)
        self.assertEqual(st.right.baud_code, 5)
        self.assertEqual(st.right.ad_speed, 2)
        self.assertEqual(st.right.raw, -123)
        self.assertTrue(st.left.online)
        self.assertEqual(st.left.addr, 2)
        self.assertEqual(st.left.baud_code, 1)
        self.assertEqual(st.left.raw, 456)

    def test_vision_frame_vectors(self) -> None:
        ex1 = bytes.fromhex("A5 01 C2 B8 32 3D 01 00 00 12 34 56 64 00 9A 8A")
        ex1_literal = bytes.fromhex("A5 01 5F B5 32 3D 01 00 00 12 34 56 64 00 8F 74")
        ex2 = bytes.fromhex("A5 00 00 00 00 00 00 00 00 12 34 56 00 00 58 87")

        f1 = decode_vision_frame(ex1)
        self.assertEqual(
            (f1.state, f1.direction, f1.distance_mode, f1.timestamp_ms, f1.t_offset_ms),
            (1, 1, 0, 0x56341200, 100),
        )
        self.assertAlmostEqual(f1.yaw_rad, 0.04363323, places=7)
        self.assertEqual(
            build_vision_frame(f1.state, f1.yaw_rad, f1.direction, f1.distance_mode,
                               f1.timestamp_ms, f1.t_offset_ms),
            ex1,
        )

        lit = decode_vision_frame(ex1_literal)
        self.assertAlmostEqual(lit.yaw_rad, 0.04363, places=6)
        self.assertEqual(build_vision_frame(1, 0.04363, 1, 0, 0x56341200, 100), ex1_literal)

        f2 = decode_vision_frame(ex2)
        self.assertEqual(
            (f2.state, f2.yaw_rad, f2.direction, f2.distance_mode, f2.timestamp_ms, f2.t_offset_ms),
            (0, 0.0, 0, 0, 0x56341200, 0),
        )
        self.assertEqual(build_vision_frame(0, 0.0, 0, 0, 0x56341200, 0), ex2)

        def raw(state=1, yaw=0.0, direction=0, distance=0, ts=0, toff=0) -> bytes:
            body = struct.pack("<BBfBBLH", 0xA5, state, yaw, direction, distance, ts, toff)
            return body + struct.pack("<H", modbus_crc16(body))

        bad_frames = [
            ex1[:14] + bytes([ex1[14] ^ 0x01]) + ex1[15:],
            ex1[:15] + bytes([ex1[15] ^ 0x80]),
            raw()[:15] + b"\x00",
            raw(state=2),
            raw(direction=3),
            raw(distance=3),
            raw(yaw=float("nan")),
            raw(yaw=float("inf")),
            raw(yaw=3.5),
            raw(yaw=-3.5),
            ex1[:15],
            ex1 + b"\x00",
        ]
        for bad in bad_frames:
            with self.assertRaises(ValueError):
                decode_vision_frame(bad)
        for bad_args in ((2, 0.0, 0, 0), (1, float("nan"), 0, 0), (1, 0.0, 3, 0), (1, 0.0, 0, 3), (1, 4.0, 0, 0)):
            with self.assertRaises(ValueError):
                build_vision_frame(*bad_args)

    def test_telemetry_vision_decode(self) -> None:
        payload = struct.pack(
            "<IfIHHHHHBBBB",
            0x11223344, 0.5, 0x55667788, 0x1234, 0x0102, 0x0304, 0x0506, 0x0708,
            0x0F, 1, 2, 1,
        )
        self.assertEqual(len(payload), 26)
        tv = decode_telemetry_vision(payload)
        self.assertEqual(tv.board_ms, 0x11223344)
        self.assertAlmostEqual(tv.yaw_rad, 0.5)
        self.assertEqual(
            (tv.vision_ts_ms, tv.t_offset_ms, tv.age_ms, tv.rx_ok, tv.rx_invalid, tv.rx_crc_errors,
             tv.flags, tv.state, tv.direction, tv.distance_mode),
            (0x55667788, 0x1234, 0x0102, 0x0304, 0x0506, 0x0708, 0x0F, 1, 2, 1),
        )
        self.assertTrue(tv.online and tv.ever_seen and tv.has_target and tv.dir_sign_mismatch)
        for bit, attr in ((0x01, "online"), (0x02, "ever_seen"), (0x04, "has_target"), (0x08, "dir_sign_mismatch")):
            single = bytearray(payload)
            single[22] = bit
            obj = decode_telemetry_vision(bytes(single))
            self.assertTrue(getattr(obj, attr))
            for other in ("online", "ever_seen", "has_target", "dir_sign_mismatch"):
                if other != attr:
                    self.assertFalse(getattr(obj, other))
        with self.assertRaises(ValueError):
            decode_telemetry_vision(payload[:25])
        with self.assertRaises(ValueError):
            decode_telemetry_vision(b"")


if __name__ == "__main__":
    unittest.main()

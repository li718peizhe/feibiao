#include "host_protocol.hpp"
#include "tension_modbus.hpp"
#include <algorithm>
#include <cstring>

namespace dart {
namespace {
void WriteU16Le(std::uint8_t *dst, std::uint16_t v) {
    dst[0] = static_cast<std::uint8_t>(v & 0xFFu);
    dst[1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
}
void WriteI16Le(std::uint8_t *dst, std::int16_t v) {
    WriteU16Le(dst, static_cast<std::uint16_t>(v));
}
void WriteU32Le(std::uint8_t *dst, std::uint32_t v) {
    dst[0] = static_cast<std::uint8_t>(v & 0xFFu);
    dst[1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
    dst[2] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
    dst[3] = static_cast<std::uint8_t>((v >> 24) & 0xFFu);
}
void WriteI32Le(std::uint8_t *dst, std::int32_t v) {
    WriteU32Le(dst, static_cast<std::uint32_t>(v));
}
void WriteF32Le(std::uint8_t *dst, float v) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    WriteU32Le(dst, bits);
}
std::uint16_t ReadU16Le(const std::uint8_t *src) {
    return static_cast<std::uint16_t>(src[0]) | (static_cast<std::uint16_t>(src[1]) << 8);
}
std::uint32_t ReadU32Le(const std::uint8_t *src) {
    return static_cast<std::uint32_t>(src[0]) |
        (static_cast<std::uint32_t>(src[1]) << 8) |
        (static_cast<std::uint32_t>(src[2]) << 16) |
        (static_cast<std::uint32_t>(src[3]) << 24);
}
float ReadF32Le(const std::uint8_t *src) {
    const std::uint32_t bits = ReadU32Le(src);
    float v = 0;
    std::memcpy(&v, &bits, sizeof(v));
    return v;
}
}

std::size_t BuildStudioFrame(HostMsgType type, std::uint8_t seq, const std::uint8_t *payload,
                             std::size_t len, std::uint8_t *out, std::size_t out_cap) {
    if (!out || len > kStudioMaxPayload || out_cap < kStudioHeaderSize + len + 2) {
        return 0;
    }
    if (len > 0 && !payload) { return 0; }
    out[0] = kStudioMagic0;
    out[1] = kStudioMagic1;
    out[2] = kStudioVersion;
    out[3] = static_cast<std::uint8_t>(type);
    out[4] = seq;
    out[5] = static_cast<std::uint8_t>(len);
    if (len > 0) {
        std::memcpy(out + kStudioHeaderSize, payload, len);
    }
    const std::uint16_t crc = ModbusCrc16(out, kStudioHeaderSize + len);
    WriteU16Le(out + kStudioHeaderSize + len, crc);
    return kStudioHeaderSize + len + 2;
}

std::size_t EncodeHelloAck(const HelloAckPayload &p, std::uint8_t *out, std::size_t out_cap) {
    if (!out || out_cap < 8) { return 0; }
    out[0] = p.proto_ver;
    out[1] = p.installed_mask;
    WriteU16Le(out + 2, p.telem_hz);
    WriteU32Le(out + 4, p.param_schema_hash);
    return 8;
}

std::size_t EncodeTelemetryFast(const TelemetryFastPayload &p, std::uint8_t *out, std::size_t out_cap) {
    if (!out || out_cap < 103) { return 0; }
    std::size_t o = 0;
    WriteU32Le(out + o, p.timestamp_ms); o += 4;
    out[o++] = p.mode;
    out[o++] = p.fault;
    out[o++] = p.step_id;
    out[o++] = p.latch_state;
    out[o++] = p.homed_mask;
    out[o++] = p.online_mask;
    WriteU16Le(out + o, p.safety_flags); o += 2;
    WriteF32Le(out + o, p.slider_l_pos); o += 4;
    WriteF32Le(out + o, p.slider_r_pos); o += 4;
    WriteF32Le(out + o, p.slider_l_vel); o += 4;
    WriteF32Le(out + o, p.slider_r_vel); o += 4;
    WriteI16Le(out + o, p.slider_l_cmd); o += 2;
    WriteI16Le(out + o, p.slider_r_cmd); o += 2;
    WriteF32Le(out + o, p.pitch_target); o += 4;
    WriteF32Le(out + o, p.pitch_pos); o += 4;
    WriteF32Le(out + o, p.pitch_vel); o += 4;
    WriteI16Le(out + o, p.pitch_cmd); o += 2;
    WriteF32Le(out + o, p.yaw_target); o += 4;
    WriteF32Le(out + o, p.yaw_pos); o += 4;
    WriteF32Le(out + o, p.yaw_vel); o += 4;
    WriteI16Le(out + o, p.yaw_cmd); o += 2;
    out[o++] = p.yaw_dual_stage;
    out[o++] = p.yaw_dual_fault;
    WriteF32Le(out + o, p.arm_pos); o += 4;
    WriteI16Le(out + o, p.arm_cmd); o += 2;
    out[o++] = static_cast<std::uint8_t>(p.arm_temp);
    WriteI32Le(out + o, p.rs485_l_raw); o += 4;
    WriteI32Le(out + o, p.rs485_r_raw); o += 4;
    WriteI16Le(out + o, p.rs485_l_force_x10); o += 2;
    WriteI16Le(out + o, p.rs485_r_force_x10); o += 2;
    out[o++] = static_cast<std::uint8_t>(p.rc_left_x);
    out[o++] = static_cast<std::uint8_t>(p.rc_right_y);
    out[o++] = static_cast<std::uint8_t>(p.rc_wheel);
    out[o++] = p.rc_switches;
    WriteU16Le(out + o, p.tick_avg_us); o += 2;
    WriteU16Le(out + o, p.tick_max_us); o += 2;
    WriteU16Le(out + o, p.late_wakes); o += 2;
    WriteU16Le(out + o, p.lock_pulse_us); o += 2; WriteU16Le(out + o, p.crank_pulse_us); o += 2;
    WriteF32Le(out + o, p.arm_target_rad); o += 4; WriteU16Le(out + o, p.arm_raw); o += 2;
    out[o++] = p.actuator_lease_mask; out[o++] = p.actuator_flags;
    return o;
}

bool DecodeActuatorCmd(const std::uint8_t *payload, std::size_t len, ActuatorCmdPayload &out) {
    if (!payload || len != 10) return false;
    out.target = payload[0]; out.op = payload[1]; out.value = ReadF32Le(payload + 2); out.speed = ReadF32Le(payload + 6); return true;
}
std::size_t EncodeActuatorAck(const ActuatorAckPayload &p, std::uint8_t *out, std::size_t out_cap) {
    if (!out || out_cap < 10) { return 0; }
    out[0] = p.req_seq; out[1] = p.target; out[2] = p.op; out[3] = p.status;
    WriteF32Le(out + 4, p.applied_value);
    WriteU16Le(out + 8, p.flags);
    return 10;
}

std::size_t EncodeTelemetryEvent(const TelemetryEventPayload &p, std::uint8_t *out, std::size_t out_cap) {
    if (!out || out_cap < 50) { return 0; }
    std::size_t o = 0;
    WriteU32Le(out + o, p.timestamp_ms); o += 4;
    out[o++] = p.darts_remaining;
    out[o++] = static_cast<std::uint8_t>(p.ref_stage);
    WriteU16Le(out + o, p.ref_stage_rem); o += 2;
    WriteU16Le(out + o, p.ref_launch_time); o += 2;
    out[o++] = p.ref_target;
    out[o++] = p.ref_hits;
    WriteU16Le(out + o, p.shot_number); o += 2;
    WriteI16Le(out + o, p.shot_pitch_mm); o += 2;
    WriteI16Le(out + o, p.shot_hold_i); o += 2;
    WriteI16Le(out + o, p.shot_check_i); o += 2;
    WriteU16Le(out + o, p.rx_frames); o += 2;
    WriteU16Le(out + o, p.rx_crc_errors); o += 2;
    WriteU16Le(out + o, p.tx_drops); o += 2;
    std::memcpy(out + o, p.step_name.data(), p.step_name.size());
    o += p.step_name.size();
    return o;
}

std::size_t EncodeTelemetryVision(const TelemetryVisionPayload &p, std::uint8_t *out, std::size_t out_cap) {
    if (!out || out_cap < 26) { return 0; }
    std::size_t o = 0;
    WriteU32Le(out + o, p.board_ms); o += 4;
    WriteF32Le(out + o, p.yaw_rad); o += 4;
    WriteU32Le(out + o, p.vision_ts_ms); o += 4;
    WriteU16Le(out + o, p.t_offset_ms); o += 2;
    WriteU16Le(out + o, p.age_ms); o += 2;
    WriteU16Le(out + o, p.rx_ok); o += 2;
    WriteU16Le(out + o, p.rx_invalid); o += 2;
    WriteU16Le(out + o, p.rx_crc_errors); o += 2;
    out[o++] = p.flags;
    out[o++] = p.state;
    out[o++] = p.direction;
    out[o++] = p.distance_mode;
    return o;
}

bool DecodeHelloHeartbeat(const std::uint8_t *payload, std::size_t len, HelloHeartbeatPayload &out) {
    if (!payload || len < 2) { return false; }
    out.telem_hz = payload[0];
    out.flags = payload[1];
    return true;
}

bool DecodeParamId(const std::uint8_t *payload, std::size_t len, std::uint16_t &param_id) {
    if (!payload || len < 2) { return false; }
    param_id = ReadU16Le(payload);
    return true;
}

bool DecodeParamSet(const std::uint8_t *payload, std::size_t len, std::uint16_t &param_id, float &value) {
    if (!payload || len < 6) { return false; }
    param_id = ReadU16Le(payload);
    value = ReadF32Le(payload + 2);
    return true;
}

bool DecodeRs485CfgWrite(const std::uint8_t *payload, std::size_t len, Rs485CfgWritePayload &out) {
    if (!payload || len != 4) { return false; }
    out.flags = payload[0];
    out.ad_speed = payload[1];
    out.filter = payload[2];
    out.zero_track = payload[3];
    return true;
}

bool DecodeRs485BaudMigrate(const std::uint8_t *payload, std::size_t len, Rs485BaudMigratePayload &out) {
    if (!payload || len != 1) { return false; }
    out.target_baud_code = payload[0];
    return true;
}

bool IsValidRs485CfgWrite(const Rs485CfgWritePayload &p) {
    if (p.flags == 0 || (p.flags & ~0x07u) != 0) { return false; }
    if ((p.flags & 0x01u) != 0 && p.ad_speed > 2) { return false; }
    if ((p.flags & 0x02u) != 0 && (p.filter < 1 || p.filter > 9)) { return false; }
    if ((p.flags & 0x04u) != 0 && p.zero_track > 10) { return false; }
    return true;
}

namespace {
void WriteStationSnapshot(std::uint8_t *dst, const Rs485StationSnapshot &s) {
    dst[0] = s.online;
    dst[1] = s.addr;
    dst[2] = s.baud_code;
    dst[3] = s.decimal_point;
    dst[4] = s.filter;
    dst[5] = s.ad_speed;
    dst[6] = s.zero_track;
    dst[7] = s.value_type;
    WriteI32Le(dst + 8, s.raw);
    WriteU16Le(dst + 12, s.reserved);
}
}

std::size_t EncodeRs485CfgStatus(const Rs485CfgStatusPayload &p, std::uint8_t *out, std::size_t out_cap) {
    if (!out || out_cap < 32) { return 0; }
    out[0] = static_cast<std::uint8_t>(p.status);
    out[1] = p.active_baud_code;
    out[2] = p.op_type;
    out[3] = p.flags;
    WriteStationSnapshot(out + 4, p.right);
    WriteStationSnapshot(out + 18, p.left);
    return 32;
}

std::size_t EncodeParamAck(std::uint16_t param_id, float actual_value, ParamAckStatus status,
                           std::uint8_t *out, std::size_t out_cap) {
    if (!out || out_cap < 7) { return 0; }
    WriteU16Le(out, param_id);
    WriteF32Le(out + 2, actual_value);
    out[6] = static_cast<std::uint8_t>(status);
    return 7;
}

std::size_t EncodeParamInfo(std::uint8_t index, std::uint8_t total, std::uint16_t param_id,
                            std::uint8_t clamp_on_oob, float min_val, float max_val,
                            float def_val, float cur_val, const char *name,
                            std::uint8_t *out, std::size_t out_cap) {
    if (!out || out_cap < 46) { return 0; }
    out[0] = index;
    out[1] = total;
    WriteU16Le(out + 2, param_id);
    out[4] = clamp_on_oob;
    out[5] = 0;
    WriteF32Le(out + 6, min_val);
    WriteF32Le(out + 10, max_val);
    WriteF32Le(out + 14, def_val);
    WriteF32Le(out + 18, cur_val);
    std::memset(out + 22, 0, 24);
    if (name) {
        const std::size_t n = std::min<std::size_t>(std::strlen(name), 23);
        std::memcpy(out + 22, name, n);
    }
    return 46;
}

void HostFrameParser::Reset() { count_ = 0; }

void HostFrameParser::DiscardFirstByte() {
    if (count_ > 1) {
        std::memmove(buf_.data(), buf_.data() + 1, count_ - 1);
        --count_;
    } else {
        count_ = 0;
    }
}

HostFrameParser::Result HostFrameParser::FeedByte(std::uint8_t byte, StudioFrame &studio_out,
                                                  VisionFrameRaw &vision_out) {
    if (count_ >= buf_.size()) {
        DiscardFirstByte();
    }
    buf_[count_++] = byte;

    while (count_ > 0) {
        if (buf_[0] == kVisionMagic) {
            // 孤立的 0xA5 噪声：state 合法值只有 0/1，第二字节更大就不是视觉帧，
            // 立刻丢掉首字节重同步，免得后面的短 Studio 帧一直等凑满 16 B。
            if (count_ >= 2 && buf_[1] > 1u) {
                DiscardFirstByte();
                continue;
            }
            if (count_ < kVisionFrameSize) { return Result::None; }
            const std::uint16_t expected = ModbusCrc16(buf_.data(), kVisionFrameSize - 2);
            const std::uint16_t actual = ReadU16Le(buf_.data() + kVisionFrameSize - 2);
            if (expected == actual) {
                std::memcpy(vision_out.bytes.data(), buf_.data(), kVisionFrameSize);
                if (count_ > kVisionFrameSize) {
                    std::memmove(buf_.data(), buf_.data() + kVisionFrameSize, count_ - kVisionFrameSize);
                }
                count_ -= kVisionFrameSize;
                ++vision_frames_;
                return Result::Vision;
            }
            ++crc_errors_;
            DiscardFirstByte();
            continue;
        }
        if (buf_[0] == kStudioMagic0) {
            if (count_ < 2) { return Result::None; }
            if (buf_[1] != kStudioMagic1) {
                DiscardFirstByte();
                continue;
            }
            if (count_ < kStudioHeaderSize) { return Result::None; }
            const std::uint8_t ver = buf_[2];
            const std::uint8_t len = buf_[5];
            if (ver != kStudioVersion || len > kStudioMaxPayload) {
                ++crc_errors_;
                DiscardFirstByte();
                continue;
            }
            const std::size_t total = kStudioHeaderSize + static_cast<std::size_t>(len) + 2;
            if (count_ < total) { return Result::None; }
            const std::uint16_t expected = ModbusCrc16(buf_.data(), kStudioHeaderSize + len);
            const std::uint16_t actual = ReadU16Le(buf_.data() + kStudioHeaderSize + len);
            if (expected == actual) {
                studio_out.type = static_cast<HostMsgType>(buf_[3]);
                studio_out.seq = buf_[4];
                studio_out.len = len;
                if (len > 0) {
                    std::memcpy(studio_out.payload.data(), buf_.data() + kStudioHeaderSize, len);
                }
                if (count_ > total) {
                    std::memmove(buf_.data(), buf_.data() + total, count_ - total);
                }
                count_ -= total;
                ++studio_frames_;
                return Result::Studio;
            }
            ++crc_errors_;
            DiscardFirstByte();
            continue;
        }
        DiscardFirstByte();
    }
    return Result::None;
}
}

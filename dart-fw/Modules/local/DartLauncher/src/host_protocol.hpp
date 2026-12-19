// DartStudio v1 二进制遥测/调参协议与视觉 0xA5 帧单口滑窗解复用。
#pragma once
#include "vision_frame.hpp"
#include <array>
#include <cstddef>
#include <cstdint>

namespace dart {
constexpr std::uint8_t kStudioMagic0 = 0xAA;
constexpr std::uint8_t kStudioMagic1 = 0x55;
constexpr std::uint8_t kStudioVersion = 0x01;
constexpr std::size_t kStudioHeaderSize = 6; // magic(2) + ver(1) + type(1) + seq(1) + len(1)
constexpr std::size_t kStudioMaxPayload = 112;
constexpr std::size_t kStudioMaxFrameSize = kStudioHeaderSize + kStudioMaxPayload + 2; // 120 B

enum class HostMsgType : std::uint8_t {
    HelloHeartbeat = 0x01,
    HelloAck = 0x02,
    TelemetryFast = 0x10,
    TelemetryEvent = 0x11,
    TelemetryVision = 0x12,
    ParamList = 0x20,
    ParamGet = 0x21,
    ParamSet = 0x22,
    ParamAck = 0x23,
    ParamReset = 0x24,
    ParamInfo = 0x25,
    Rs485CfgRead = 0x30,
    Rs485CfgWrite = 0x31,
    Rs485CfgStatus = 0x32,
    Rs485BaudMigrate = 0x33,
    ActuatorCmd = 0x40,
    ActuatorAck = 0x41,
    ActuatorReleaseAll = 0x42,
};

struct ActuatorCmdPayload { std::uint8_t target = 0; std::uint8_t op = 0; float value = 0; float speed = 0; };
struct ActuatorAckPayload { std::uint8_t req_seq = 0; std::uint8_t target = 0; std::uint8_t op = 0; std::uint8_t status = 0; float applied_value = 0; std::uint16_t flags = 0; };

struct Rs485CfgWritePayload {
    std::uint8_t flags = 0;      // bit0=写07速度, bit1=写06滤波, bit2=写08零点跟踪
    std::uint8_t ad_speed = 2;   // 0..2: 10/20/80Hz
    std::uint8_t filter = 1;     // 1..9
    std::uint8_t zero_track = 0; // 0..10
};

struct Rs485BaudMigratePayload {
    std::uint8_t target_baud_code = 5; // 0..5
};

enum class Rs485CfgStatusCode : std::uint8_t {
    Ok = 0,
    Busy = 1,
    ForbiddenState = 2,
    InvalidArg = 3,
    NeedPowerCycle = 4,
    PartialFail = 5,
    ReadVerifyFail = 6,
};

struct Rs485StationSnapshot {
    std::uint8_t online = 0;
    std::uint8_t addr = 0;
    std::uint8_t baud_code = 0xFF;
    std::uint8_t decimal_point = 0;
    std::uint8_t filter = 0;
    std::uint8_t ad_speed = 0;
    std::uint8_t zero_track = 0;
    std::uint8_t value_type = 0;
    std::int32_t raw = 0;
    std::uint16_t reserved = 0;
};

struct Rs485CfgStatusPayload {
    Rs485CfgStatusCode status = Rs485CfgStatusCode::Ok;
    std::uint8_t active_baud_code = 0xFF;
    std::uint8_t op_type = 0x30;
    std::uint8_t flags = 0; // bit0=mixed_baud
    Rs485StationSnapshot right{};
    Rs485StationSnapshot left{};
};

enum class ParamAckStatus : std::uint8_t {
    Ok = 0,
    Clamped = 1,
    UnknownParam = 2,
    ForbiddenState = 3,
    InvalidValue = 4,
    SchemaOrCrcError = 5,
};

struct StudioFrame {
    HostMsgType type = HostMsgType::HelloHeartbeat;
    std::uint8_t seq = 0;
    std::uint8_t len = 0;
    std::array<std::uint8_t, kStudioMaxPayload> payload{};
};

struct VisionFrameRaw {
    std::array<std::uint8_t, kVisionFrameSize> bytes{};
};

struct HelloHeartbeatPayload {
    std::uint8_t telem_hz = 50; // 0=回退文本，10/20/50/100 Hz
    std::uint8_t flags = 0;     // bit0=静音文本 OnMonitor
};

struct HelloAckPayload {
    std::uint8_t proto_ver = kStudioVersion;
    std::uint8_t installed_mask = 0; // bit0..4: slider, pitch, yaw, arm, crank; bit5: magnet
    std::uint16_t telem_hz = 50;
    std::uint32_t param_schema_hash = 0;
};

struct TelemetryFastPayload {
    std::uint32_t timestamp_ms = 0;
    std::uint8_t mode = 0;
    std::uint8_t fault = 0;
    std::uint8_t step_id = 0;
    std::uint8_t latch_state = 0;
    std::uint8_t homed_mask = 0;
    std::uint8_t online_mask = 0;
    std::uint16_t safety_flags = 0; // bit0=SliderMustHold,1=match_override,2=estop,3=gate_open,4=all_homed,5=busy,6=competition,7=magnet_on,8=vision_online,9=vision_has_target
    float slider_l_pos = 0;
    float slider_r_pos = 0;
    float slider_l_vel = 0;
    float slider_r_vel = 0;
    std::int16_t slider_l_cmd = 0;
    std::int16_t slider_r_cmd = 0;
    float pitch_target = 0;
    float pitch_pos = 0;
    float pitch_vel = 0;
    std::int16_t pitch_cmd = 0;
    float yaw_target = 0;
    float yaw_pos = 0;
    float yaw_vel = 0;
    std::int16_t yaw_cmd = 0;
    std::uint8_t yaw_dual_stage = 0;
    std::uint8_t yaw_dual_fault = 0;
    float arm_pos = 0;
    std::int16_t arm_cmd = 0;
    std::int8_t arm_temp = 0;
    std::int32_t rs485_l_raw = 0;
    std::int32_t rs485_r_raw = 0;
    std::int16_t rs485_l_force_x10 = 0;
    std::int16_t rs485_r_force_x10 = 0;
    std::int8_t rc_left_x = 0;
    std::int8_t rc_right_y = 0;
    std::int8_t rc_wheel = 0;
    std::uint8_t rc_switches = 0; // low 2 bits: right, next 2 bits: left (0=D,1=M,2=U)
    std::uint16_t tick_avg_us = 0;
    std::uint16_t tick_max_us = 0;
    std::uint16_t late_wakes = 0;
    std::uint16_t lock_pulse_us = 0;
    std::uint16_t crank_pulse_us = 0;
    float arm_target_rad = 0;
    std::uint16_t arm_raw = 0;
    std::uint8_t actuator_lease_mask = 0;
    std::uint8_t actuator_flags = 0;
};

struct TelemetryEventPayload {
    std::uint32_t timestamp_ms = 0;
    std::uint8_t darts_remaining = 0;
    std::int8_t ref_stage = -1;
    std::uint16_t ref_stage_rem = 0;
    std::uint16_t ref_launch_time = 0;
    std::uint8_t ref_target = 0;
    std::uint8_t ref_hits = 0;
    std::uint16_t shot_number = 0;
    std::int16_t shot_pitch_mm = 0;
    std::int16_t shot_hold_i = 0;
    std::int16_t shot_check_i = 0;
    std::uint16_t rx_frames = 0;
    std::uint16_t rx_crc_errors = 0;
    std::uint16_t tx_drops = 0;
    std::array<char, 24> step_name{};
};

// 视觉只读诊断，固定 26 B 小端；不参与安全/控制。
struct TelemetryVisionPayload {
    std::uint32_t board_ms = 0;
    float yaw_rad = 0;
    std::uint32_t vision_ts_ms = 0;
    std::uint16_t t_offset_ms = 0;
    std::uint16_t age_ms = 0xFFFFu;
    std::uint16_t rx_ok = 0;
    std::uint16_t rx_invalid = 0;
    std::uint16_t rx_crc_errors = 0;
    std::uint8_t flags = 0; // bit0=online,1=ever_seen,2=has_target,3=dir_sign_mismatch
    std::uint8_t state = 0;
    std::uint8_t direction = 0;
    std::uint8_t distance_mode = 0;
};

// 编码为完整 Studio 帧（返回写入字节数，失败返回 0）。
std::size_t BuildStudioFrame(HostMsgType type, std::uint8_t seq, const std::uint8_t *payload,
                             std::size_t len, std::uint8_t *out, std::size_t out_cap);

std::size_t EncodeHelloAck(const HelloAckPayload &p, std::uint8_t *out, std::size_t out_cap);
std::size_t EncodeTelemetryFast(const TelemetryFastPayload &p, std::uint8_t *out, std::size_t out_cap);
bool DecodeActuatorCmd(const std::uint8_t *payload, std::size_t len, ActuatorCmdPayload &out);
std::size_t EncodeActuatorAck(const ActuatorAckPayload &p, std::uint8_t *out, std::size_t out_cap);
std::size_t EncodeTelemetryEvent(const TelemetryEventPayload &p, std::uint8_t *out, std::size_t out_cap);
std::size_t EncodeTelemetryVision(const TelemetryVisionPayload &p, std::uint8_t *out, std::size_t out_cap);

bool DecodeHelloHeartbeat(const std::uint8_t *payload, std::size_t len, HelloHeartbeatPayload &out);
bool DecodeParamId(const std::uint8_t *payload, std::size_t len, std::uint16_t &param_id);
bool DecodeParamSet(const std::uint8_t *payload, std::size_t len, std::uint16_t &param_id, float &value);
bool DecodeRs485CfgWrite(const std::uint8_t *payload, std::size_t len, Rs485CfgWritePayload &out);
bool DecodeRs485BaudMigrate(const std::uint8_t *payload, std::size_t len, Rs485BaudMigratePayload &out);
bool IsValidRs485CfgWrite(const Rs485CfgWritePayload &p);
std::size_t EncodeRs485CfgStatus(const Rs485CfgStatusPayload &p, std::uint8_t *out, std::size_t out_cap);

std::size_t EncodeParamAck(std::uint16_t param_id, float actual_value, ParamAckStatus status,
                           std::uint8_t *out, std::size_t out_cap);
std::size_t EncodeParamInfo(std::uint8_t index, std::uint8_t total, std::uint16_t param_id,
                            std::uint8_t clamp_on_oob, float min_val, float max_val,
                            float def_val, float cur_val, const char *name,
                            std::uint8_t *out, std::size_t out_cap);

class HostFrameParser {
public:
    enum class Result : std::uint8_t { None, Studio, Vision };
    Result FeedByte(std::uint8_t byte, StudioFrame &studio_out, VisionFrameRaw &vision_out);
    void Reset();
    std::uint32_t StudioFrames() const { return studio_frames_; }
    std::uint32_t VisionFrames() const { return vision_frames_; }
    std::uint32_t CrcErrors() const { return crc_errors_; }
private:
    void DiscardFirstByte();
    std::array<std::uint8_t, kStudioMaxFrameSize> buf_{};
    std::size_t count_ = 0;
    std::uint32_t studio_frames_ = 0;
    std::uint32_t vision_frames_ = 0;
    std::uint32_t crc_errors_ = 0;
};
}

// 白名单在线调参表、双缓冲参数存储与安全门控判定（首期仅改 RAM）。
#pragma once
#include "dart_params.hpp"
#include "host_protocol.hpp"
#include "mode_logic.hpp"
#include "safety.hpp"
#include <array>
#include <cstddef>
#include <cstdint>

namespace dart {
enum class ParamId : std::uint16_t {
    SliderPosKp = 1,
    SliderPosKi = 2,
    SliderPosKd = 3,
    SliderPosMaxOut = 4,
    SliderSpeedKp = 5,
    SliderSpeedKi = 6,
    SliderSpeedKd = 7,
    SliderSpeedMaxOut = 8,
    SliderSpeedMaxIout = 9,

    YawPosKp = 10,
    YawPosKi = 11,
    YawPosKd = 12,
    YawPosMaxOut = 13,
    YawSpeedKp = 14,
    YawSpeedKi = 15,
    YawSpeedKd = 16,
    YawSpeedMaxOut = 17,
    YawSpeedMaxIout = 18,
    YawCenterSpeed = 19,
    ManualYawSpeed = 20,

    PitchPosKp = 21,
    PitchPosKi = 22,
    PitchPosKd = 23,
    PitchPosMaxOut = 24,
    PitchSpeedKp = 25,
    PitchSpeedKi = 26,
    PitchSpeedKd = 27,
    PitchSpeedMaxOut = 28,
    PitchSpeedMaxIout = 29,

    ArmSpeedKp = 30,
    ArmSpeedKi = 31,
    ArmSpeedKd = 32,
    ArmSpeedMaxOut = 33,
    ArmSpeedMaxIout = 34,
    ArmSpeed = 35,
    ServoSpeed = 36,

    // 37..44 保留给 5l；5m 使用 45..46；47 预留给 5p；5q 使用 48..50。
    VisionYawGain = 45,
    VisionAimTolerance = 46,
    TensionTargetN = 48,
    TensionAimToleranceN = 49,
    TensionPitchGain = 50,
};

struct ParamDesc {
    ParamId id;
    const char *name;
    float min_val;
    float max_val;
    float default_val;
    bool clamp_on_oob;
};

struct RuntimeParams {
    PidGains slider_pos = kSliderPos;
    PidGains slider_speed = kSliderSpeed;
    PidGains yaw_pos = kYawPos;
    PidGains yaw_speed = kYawSpeed;
    double yaw_center_speed = kYawCenterSpeed;
    double manual_yaw_speed = kManualYawSpeed;
    PidGains pitch_pos = kPitchPos;
    PidGains pitch_speed = kPitchSpeed;
    PidGains arm_speed_gains = kArmSpeedGains;
    double arm_speed = kArmSpeed;
    double servo_speed = kServoSpeed;
    double vision_yaw_gain = kVisionYawGain;
    double vision_aim_tolerance = kVisionAimTolerance;
    double tension_target_n = 0;
    double tension_aim_tolerance_n = 1.5;
    double tension_pitch_gain = 0.0025;
};

struct ParamWriteGate {
    Mode mode = Mode::Powerless;
    SafetyFault fault = SafetyFault::None;
    LatchState latch_state = LatchState::Unknown;
    bool match_override = false;
    bool estop = false;
    bool busy = false;
    bool homing = false;
    bool cocking = false;
    bool decocking = false;
    bool slider_must_hold = false;
    ManualGroup group = ManualGroup::Aim;
};

bool CanWriteParams(const ParamWriteGate &gate);
void ApplyRuntimeManualSpeeds(ModeCommand &cmd, const RuntimeParams &rp);

class TunableParamStore {
public:
    TunableParamStore();

    std::size_t Count() const;
    const ParamDesc *Descriptors() const;
    const ParamDesc *FindDesc(std::uint16_t raw_id) const;
    std::uint32_t SchemaHash() const { return schema_hash_; }

    bool GetParam(std::uint16_t raw_id, float &value_out, bool from_staging = false) const;
    ParamAckStatus SetParam(std::uint16_t raw_id, float value, const ParamWriteGate &gate, float &actual_out);
    ParamAckStatus ResetAll(const ParamWriteGate &gate);

    // 10 ms 拍安全点双缓冲切换：仅当 pending_ 且允许写入时交换 active 与 staging，返回是否发生切换。
    bool CommitSwap(const ParamWriteGate &gate);
    bool PendingSwap() const { return pending_swap_; }
    std::uint32_t ActiveVersion() const { return active_version_; }
    // 每次写入 48 都会递增 staging 序号，提交后 active 序号变化用于单次武装。
    std::uint32_t ActiveTensionSeq() const { return active_tension_seq_; }
    const RuntimeParams &Active() const { return buffers_[active_index_]; }

private:
    static float ReadField(const RuntimeParams &p, ParamId id);
    static void WriteField(RuntimeParams &p, ParamId id, float v);

    std::array<RuntimeParams, 2> buffers_{};
    std::size_t active_index_ = 0;
    bool pending_swap_ = false;
    bool pending_tension_only_ = false;
    std::uint32_t staging_tension_seq_ = 0;
    std::uint32_t active_tension_seq_ = 0;
    std::uint32_t active_version_ = 1;
    std::uint32_t schema_hash_ = 0;
};
}

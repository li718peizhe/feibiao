#include "tunable_params.hpp"
#include <cmath>
#include <cstring>

namespace dart {
namespace {
constexpr ParamDesc kParamTable[] = {
    {ParamId::SliderPosKp, "kSliderPos.kp", 0.005f, 1.0f, static_cast<float>(kSliderPos.kp), false},
    {ParamId::SliderPosKi, "kSliderPos.ki", 0.0f, 0.5f, static_cast<float>(kSliderPos.ki), false},
    {ParamId::SliderPosKd, "kSliderPos.kd", 0.0f, 2.0f, static_cast<float>(kSliderPos.kd), false},
    {ParamId::SliderPosMaxOut, "kSliderPos.max_out", 500.0f, 6000.0f, static_cast<float>(kSliderPos.max_out), true},
    {ParamId::SliderSpeedKp, "kSliderSpeed.kp", 1.0f, 80.0f, static_cast<float>(kSliderSpeed.kp), false},
    {ParamId::SliderSpeedKi, "kSliderSpeed.ki", 0.0f, 5.0f, static_cast<float>(kSliderSpeed.ki), false},
    {ParamId::SliderSpeedKd, "kSliderSpeed.kd", 0.0f, 10.0f, static_cast<float>(kSliderSpeed.kd), false},
    {ParamId::SliderSpeedMaxOut, "kSliderSpeed.max_out", 500.0f, static_cast<float>(kSliderCurrentCap),
     static_cast<float>(kSliderSpeed.max_out), true},
    {ParamId::SliderSpeedMaxIout, "kSliderSpeed.max_iout", 0.0f, static_cast<float>(kSliderCurrentCap),
     static_cast<float>(kSliderSpeed.max_iout), true},

    {ParamId::YawPosKp, "kYawPos.kp", 0.005f, 1.0f, static_cast<float>(kYawPos.kp), false},
    {ParamId::YawPosKi, "kYawPos.ki", 0.0f, 0.5f, static_cast<float>(kYawPos.ki), false},
    {ParamId::YawPosKd, "kYawPos.kd", 0.0f, 2.0f, static_cast<float>(kYawPos.kd), false},
    {ParamId::YawPosMaxOut, "kYawPos.max_out", 500.0f, 15000.0f, static_cast<float>(kYawPos.max_out), true},
    {ParamId::YawSpeedKp, "kYawSpeed.kp", 0.5f, 30.0f, static_cast<float>(kYawSpeed.kp), false},
    {ParamId::YawSpeedKi, "kYawSpeed.ki", 0.0f, 2.0f, static_cast<float>(kYawSpeed.ki), false},
    {ParamId::YawSpeedKd, "kYawSpeed.kd", 0.0f, 5.0f, static_cast<float>(kYawSpeed.kd), false},
    {ParamId::YawSpeedMaxOut, "kYawSpeed.max_out", 100.0f, static_cast<float>(kYawCurrentCap),
     static_cast<float>(kYawSpeed.max_out), true},
    {ParamId::YawSpeedMaxIout, "kYawSpeed.max_iout", 0.0f, static_cast<float>(kYawCurrentCap),
     static_cast<float>(kYawSpeed.max_iout), true},
    {ParamId::YawCenterSpeed, "kYawCenterSpeed", 1.0f, 30.0f, static_cast<float>(kYawCenterSpeed), false},
    {ParamId::ManualYawSpeed, "kManualYawSpeed", 1.0f, 30.0f, static_cast<float>(kManualYawSpeed), false},

    {ParamId::PitchPosKp, "kPitchPos.kp", 0.005f, 1.0f, static_cast<float>(kPitchPos.kp), false},
    {ParamId::PitchPosKi, "kPitchPos.ki", 0.0f, 0.5f, static_cast<float>(kPitchPos.ki), false},
    {ParamId::PitchPosKd, "kPitchPos.kd", 0.0f, 2.0f, static_cast<float>(kPitchPos.kd), false},
    {ParamId::PitchPosMaxOut, "kPitchPos.max_out", 500.0f, 15000.0f, static_cast<float>(kPitchPos.max_out), true},
    {ParamId::PitchSpeedKp, "kPitchSpeed.kp", 1.0f, 80.0f, static_cast<float>(kPitchSpeed.kp), false},
    {ParamId::PitchSpeedKi, "kPitchSpeed.ki", 0.0f, 5.0f, static_cast<float>(kPitchSpeed.ki), false},
    {ParamId::PitchSpeedKd, "kPitchSpeed.kd", 0.0f, 10.0f, static_cast<float>(kPitchSpeed.kd), false},
    {ParamId::PitchSpeedMaxOut, "kPitchSpeed.max_out", 500.0f, static_cast<float>(kPitchCurrentCap),
     static_cast<float>(kPitchSpeed.max_out), true},
    {ParamId::PitchSpeedMaxIout, "kPitchSpeed.max_iout", 0.0f, static_cast<float>(kPitchCurrentCap),
     static_cast<float>(kPitchSpeed.max_iout), true},

    {ParamId::ArmSpeedKp, "kArmSpeedGains.kp", 30.0f, 300.0f, static_cast<float>(kArmSpeedGains.kp), false},
    {ParamId::ArmSpeedKi, "kArmSpeedGains.ki", 0.0f, 5.0f, static_cast<float>(kArmSpeedGains.ki), false},
    {ParamId::ArmSpeedKd, "kArmSpeedGains.kd", 0.0f, 10.0f, static_cast<float>(kArmSpeedGains.kd), false},
    {ParamId::ArmSpeedMaxOut, "kArmSpeedGains.max_out", 500.0f, static_cast<float>(kArmCurrentCap),
     static_cast<float>(kArmSpeedGains.max_out), true},
    {ParamId::ArmSpeedMaxIout, "kArmSpeedGains.max_iout", 0.0f, static_cast<float>(kArmCurrentCap),
     static_cast<float>(kArmSpeedGains.max_iout), true},
    {ParamId::ArmSpeed, "kArmSpeed", 0.5f, 5.0f, static_cast<float>(kArmSpeed), false},
    {ParamId::ServoSpeed, "kServoSpeed", 1.0f, 7.0f, static_cast<float>(kServoSpeed), false},

    {ParamId::VisionYawGain, "kVisionYawGain", -3000.0f, 3000.0f, static_cast<float>(kVisionYawGain), true},
    {ParamId::VisionAimTolerance, "kVisionAimTolerance", 0.0005f, 0.0175f,
     static_cast<float>(kVisionAimTolerance), true},

    {ParamId::TensionTargetN, "kTensionTargetN", 0.0f, 230.0f, 0.0f, true},
    {ParamId::TensionAimToleranceN, "kTensionAimToleranceN", 0.5f, 10.0f, 1.5f, true},
    {ParamId::TensionPitchGain, "kTensionPitchGain", 0.0f, 0.010f, 0.0025f, true},
};

std::uint32_t Fnv1aMix(std::uint32_t hash, const void *data, std::size_t len) {
    const auto *bytes = static_cast<const std::uint8_t *>(data);
    for (std::size_t i = 0; i < len; ++i) {
        hash ^= bytes[i];
        hash *= 16777619u;
    }
    return hash;
}

std::uint32_t ComputeSchemaHash() {
    std::uint32_t h = 2166136261u;
    for (const auto &d : kParamTable) {
        const std::uint16_t id = static_cast<std::uint16_t>(d.id);
        h = Fnv1aMix(h, &id, sizeof(id));
        h = Fnv1aMix(h, d.name, std::strlen(d.name));
        h = Fnv1aMix(h, &d.min_val, sizeof(d.min_val));
        h = Fnv1aMix(h, &d.max_val, sizeof(d.max_val));
    }
    return h;
}

bool IsTensionParam(ParamId id) {
    return id == ParamId::TensionTargetN || id == ParamId::TensionAimToleranceN ||
           id == ParamId::TensionPitchGain;
}

bool BaseWriteAllowed(const ParamWriteGate &gate) {
    if (gate.match_override || gate.estop || gate.busy || gate.homing ||
        gate.cocking || gate.decocking || gate.slider_must_hold) {
        return false;
    }
    if (gate.fault != SafetyFault::None) { return false; }
    return gate.mode == Mode::Powerless || gate.mode == Mode::Manual;
}

// 48..50 专用白名单：非零 48 只允许手动 Aim 组已上膛；48=0 停止与 49/50 只需基础空闲门控。
bool CanWriteTensionParam(const ParamWriteGate &gate, ParamId id, float value) {
    if (!BaseWriteAllowed(gate)) { return false; }
    if (id == ParamId::TensionTargetN && value > 0.0f) {
        return gate.mode == Mode::Manual && gate.group == ManualGroup::Aim &&
               gate.latch_state == LatchState::Latched;
    }
    return true;
}
}

bool CanWriteParams(const ParamWriteGate &gate) {
    if (gate.match_override || gate.estop || gate.busy || gate.homing ||
        gate.cocking || gate.decocking || gate.slider_must_hold) {
        return false;
    }
    if (gate.latch_state == LatchState::Latched || gate.fault != SafetyFault::None) {
        return false;
    }
    return gate.mode == Mode::Powerless || gate.mode == Mode::Manual;
}

void ApplyRuntimeManualSpeeds(ModeCommand &cmd, const RuntimeParams &rp) {
    if (kManualYawSpeed > 0) {
        cmd.yaw_rate *= rp.manual_yaw_speed / kManualYawSpeed;
    }
    if (kArmSpeed > 0) {
        cmd.arm_rate *= rp.arm_speed / kArmSpeed;
    }
    if (kServoSpeed > 0) {
        const double servo_scale = rp.servo_speed / kServoSpeed;
        cmd.lock_rate *= servo_scale;
        cmd.crank_rate *= servo_scale;
    }
}

TunableParamStore::TunableParamStore() : schema_hash_(ComputeSchemaHash()) {
    buffers_[0] = RuntimeParams{};
    buffers_[1] = RuntimeParams{};
}

std::size_t TunableParamStore::Count() const {
    return sizeof(kParamTable) / sizeof(kParamTable[0]);
}

const ParamDesc *TunableParamStore::Descriptors() const {
    return kParamTable;
}

const ParamDesc *TunableParamStore::FindDesc(std::uint16_t raw_id) const {
    for (const auto &d : kParamTable) {
        if (static_cast<std::uint16_t>(d.id) == raw_id) {
            return &d;
        }
    }
    return nullptr;
}

float TunableParamStore::ReadField(const RuntimeParams &p, ParamId id) {
    switch (id) {
    case ParamId::SliderPosKp: return static_cast<float>(p.slider_pos.kp);
    case ParamId::SliderPosKi: return static_cast<float>(p.slider_pos.ki);
    case ParamId::SliderPosKd: return static_cast<float>(p.slider_pos.kd);
    case ParamId::SliderPosMaxOut: return static_cast<float>(p.slider_pos.max_out);
    case ParamId::SliderSpeedKp: return static_cast<float>(p.slider_speed.kp);
    case ParamId::SliderSpeedKi: return static_cast<float>(p.slider_speed.ki);
    case ParamId::SliderSpeedKd: return static_cast<float>(p.slider_speed.kd);
    case ParamId::SliderSpeedMaxOut: return static_cast<float>(p.slider_speed.max_out);
    case ParamId::SliderSpeedMaxIout: return static_cast<float>(p.slider_speed.max_iout);

    case ParamId::YawPosKp: return static_cast<float>(p.yaw_pos.kp);
    case ParamId::YawPosKi: return static_cast<float>(p.yaw_pos.ki);
    case ParamId::YawPosKd: return static_cast<float>(p.yaw_pos.kd);
    case ParamId::YawPosMaxOut: return static_cast<float>(p.yaw_pos.max_out);
    case ParamId::YawSpeedKp: return static_cast<float>(p.yaw_speed.kp);
    case ParamId::YawSpeedKi: return static_cast<float>(p.yaw_speed.ki);
    case ParamId::YawSpeedKd: return static_cast<float>(p.yaw_speed.kd);
    case ParamId::YawSpeedMaxOut: return static_cast<float>(p.yaw_speed.max_out);
    case ParamId::YawSpeedMaxIout: return static_cast<float>(p.yaw_speed.max_iout);
    case ParamId::YawCenterSpeed: return static_cast<float>(p.yaw_center_speed);
    case ParamId::ManualYawSpeed: return static_cast<float>(p.manual_yaw_speed);

    case ParamId::PitchPosKp: return static_cast<float>(p.pitch_pos.kp);
    case ParamId::PitchPosKi: return static_cast<float>(p.pitch_pos.ki);
    case ParamId::PitchPosKd: return static_cast<float>(p.pitch_pos.kd);
    case ParamId::PitchPosMaxOut: return static_cast<float>(p.pitch_pos.max_out);
    case ParamId::PitchSpeedKp: return static_cast<float>(p.pitch_speed.kp);
    case ParamId::PitchSpeedKi: return static_cast<float>(p.pitch_speed.ki);
    case ParamId::PitchSpeedKd: return static_cast<float>(p.pitch_speed.kd);
    case ParamId::PitchSpeedMaxOut: return static_cast<float>(p.pitch_speed.max_out);
    case ParamId::PitchSpeedMaxIout: return static_cast<float>(p.pitch_speed.max_iout);

    case ParamId::ArmSpeedKp: return static_cast<float>(p.arm_speed_gains.kp);
    case ParamId::ArmSpeedKi: return static_cast<float>(p.arm_speed_gains.ki);
    case ParamId::ArmSpeedKd: return static_cast<float>(p.arm_speed_gains.kd);
    case ParamId::ArmSpeedMaxOut: return static_cast<float>(p.arm_speed_gains.max_out);
    case ParamId::ArmSpeedMaxIout: return static_cast<float>(p.arm_speed_gains.max_iout);
    case ParamId::ArmSpeed: return static_cast<float>(p.arm_speed);
    case ParamId::ServoSpeed: return static_cast<float>(p.servo_speed);

    case ParamId::VisionYawGain: return static_cast<float>(p.vision_yaw_gain);
    case ParamId::VisionAimTolerance: return static_cast<float>(p.vision_aim_tolerance);

    case ParamId::TensionTargetN: return static_cast<float>(p.tension_target_n);
    case ParamId::TensionAimToleranceN: return static_cast<float>(p.tension_aim_tolerance_n);
    case ParamId::TensionPitchGain: return static_cast<float>(p.tension_pitch_gain);
    }
    return 0.0f;
}

void TunableParamStore::WriteField(RuntimeParams &p, ParamId id, float v) {
    switch (id) {
    case ParamId::SliderPosKp: p.slider_pos.kp = v; break;
    case ParamId::SliderPosKi: p.slider_pos.ki = v; break;
    case ParamId::SliderPosKd: p.slider_pos.kd = v; break;
    case ParamId::SliderPosMaxOut: p.slider_pos.max_out = v; break;
    case ParamId::SliderSpeedKp: p.slider_speed.kp = v; break;
    case ParamId::SliderSpeedKi: p.slider_speed.ki = v; break;
    case ParamId::SliderSpeedKd: p.slider_speed.kd = v; break;
    case ParamId::SliderSpeedMaxOut: p.slider_speed.max_out = v; break;
    case ParamId::SliderSpeedMaxIout: p.slider_speed.max_iout = v; break;

    case ParamId::YawPosKp: p.yaw_pos.kp = v; break;
    case ParamId::YawPosKi: p.yaw_pos.ki = v; break;
    case ParamId::YawPosKd: p.yaw_pos.kd = v; break;
    case ParamId::YawPosMaxOut: p.yaw_pos.max_out = v; break;
    case ParamId::YawSpeedKp: p.yaw_speed.kp = v; break;
    case ParamId::YawSpeedKi: p.yaw_speed.ki = v; break;
    case ParamId::YawSpeedKd: p.yaw_speed.kd = v; break;
    case ParamId::YawSpeedMaxOut: p.yaw_speed.max_out = v; break;
    case ParamId::YawSpeedMaxIout: p.yaw_speed.max_iout = v; break;
    case ParamId::YawCenterSpeed: p.yaw_center_speed = v; break;
    case ParamId::ManualYawSpeed: p.manual_yaw_speed = v; break;

    case ParamId::PitchPosKp: p.pitch_pos.kp = v; break;
    case ParamId::PitchPosKi: p.pitch_pos.ki = v; break;
    case ParamId::PitchPosKd: p.pitch_pos.kd = v; break;
    case ParamId::PitchPosMaxOut: p.pitch_pos.max_out = v; break;
    case ParamId::PitchSpeedKp: p.pitch_speed.kp = v; break;
    case ParamId::PitchSpeedKi: p.pitch_speed.ki = v; break;
    case ParamId::PitchSpeedKd: p.pitch_speed.kd = v; break;
    case ParamId::PitchSpeedMaxOut: p.pitch_speed.max_out = v; break;
    case ParamId::PitchSpeedMaxIout: p.pitch_speed.max_iout = v; break;

    case ParamId::ArmSpeedKp: p.arm_speed_gains.kp = v; break;
    case ParamId::ArmSpeedKi: p.arm_speed_gains.ki = v; break;
    case ParamId::ArmSpeedKd: p.arm_speed_gains.kd = v; break;
    case ParamId::ArmSpeedMaxOut: p.arm_speed_gains.max_out = v; break;
    case ParamId::ArmSpeedMaxIout: p.arm_speed_gains.max_iout = v; break;
    case ParamId::ArmSpeed: p.arm_speed = v; break;
    case ParamId::ServoSpeed: p.servo_speed = v; break;

    case ParamId::VisionYawGain: p.vision_yaw_gain = v; break;
    case ParamId::VisionAimTolerance: p.vision_aim_tolerance = v; break;

    case ParamId::TensionTargetN: p.tension_target_n = v; break;
    case ParamId::TensionAimToleranceN: p.tension_aim_tolerance_n = v; break;
    case ParamId::TensionPitchGain: p.tension_pitch_gain = v; break;
    }
}

bool TunableParamStore::GetParam(std::uint16_t raw_id, float &value_out, bool from_staging) const {
    const ParamDesc *desc = FindDesc(raw_id);
    if (!desc) { return false; }
    const std::size_t idx = (from_staging && pending_swap_) ? (1 - active_index_) : active_index_;
    value_out = ReadField(buffers_[idx], desc->id);
    return true;
}

ParamAckStatus TunableParamStore::SetParam(std::uint16_t raw_id, float value, const ParamWriteGate &gate,
                                           float &actual_out) {
    const ParamDesc *desc = FindDesc(raw_id);
    if (!desc) {
        actual_out = 0.0f;
        return ParamAckStatus::UnknownParam;
    }
    const std::size_t staging_idx = 1 - active_index_;
    if (!pending_swap_) {
        buffers_[staging_idx] = buffers_[active_index_];
    }
    actual_out = ReadField(buffers_[staging_idx], desc->id);

    const bool tension_param = IsTensionParam(desc->id);
    if (tension_param) {
        if (!CanWriteTensionParam(gate, desc->id, value)) {
            return ParamAckStatus::ForbiddenState;
        }
    } else if (!CanWriteParams(gate)) {
        return ParamAckStatus::ForbiddenState;
    }
    if (!std::isfinite(value)) {
        return ParamAckStatus::InvalidValue;
    }
    ParamAckStatus status = ParamAckStatus::Ok;
    float target = value;
    if (value < desc->min_val || value > desc->max_val) {
        if (!desc->clamp_on_oob) {
            return ParamAckStatus::InvalidValue;
        }
        target = value < desc->min_val ? desc->min_val : desc->max_val;
        status = ParamAckStatus::Clamped;
    }
    WriteField(buffers_[staging_idx], desc->id, target);
    actual_out = target;
    if (tension_param) {
        if (!pending_swap_) { pending_tension_only_ = true; }
        if (desc->id == ParamId::TensionTargetN) { ++staging_tension_seq_; }
    } else {
        pending_tension_only_ = false;
    }
    pending_swap_ = true;
    return status;
}

ParamAckStatus TunableParamStore::ResetAll(const ParamWriteGate &gate) {
    if (!CanWriteParams(gate)) {
        return ParamAckStatus::ForbiddenState;
    }
    const std::size_t staging_idx = 1 - active_index_;
    buffers_[staging_idx] = RuntimeParams{};
    pending_tension_only_ = false;
    pending_swap_ = true;
    return ParamAckStatus::Ok;
}

bool TunableParamStore::CommitSwap(const ParamWriteGate &gate) {
    if (!pending_swap_) { return false; }
    const bool allowed = pending_tension_only_ ? BaseWriteAllowed(gate) : CanWriteParams(gate);
    if (!allowed) { return false; }
    active_index_ = 1 - active_index_;
    pending_swap_ = false;
    pending_tension_only_ = false;
    active_tension_seq_ = staging_tension_seq_;
    ++active_version_;
    return true;
}
}

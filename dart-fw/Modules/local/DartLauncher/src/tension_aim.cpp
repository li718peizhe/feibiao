#include "tension_aim.hpp"

namespace dart {
bool TensionGateOk(const TensionGateInput &in) {
    return in.pitch_installed && in.pitch_homed && !in.pitch_homing &&
        in.mode == Mode::Manual && in.group == ManualGroup::Aim && in.pitch_rate == 0.0 &&
        in.latch_state == LatchState::Released && !in.sequence_busy && !in.slider_must_hold &&
        in.fault == SafetyFault::None && !in.estop && !in.match_override &&
        !in.leave_manual && in.remote_online &&
        in.target_mm > kTensionPitchDisableThresholdMm;
}

void TensionArmOnSeqChange(bool &armed, std::uint32_t &applied_seq,
                           std::uint32_t new_seq, double target_mm) {
    if (new_seq == applied_seq) { return; }
    applied_seq = new_seq;
    armed = target_mm > kTensionPitchDisableThresholdMm;
}

bool TensionArmAllow(bool &armed, bool gate_ok) {
    if (!gate_ok) { armed = false; }
    return gate_ok && armed;
}

void TensionAim::Reset() {
    state_ = TensionAimState::Disabled;
    last_ms_ = 0;
    run_start_ms_ = 0;
    stable_ms_ = 0;
    settled_prev_ = false;
    limit_clamped_ = false;
}

TensionAimOutput TensionAim::Update(const TensionAimInput &in) {
    TensionAimOutput out{};
    if (!in.allow || in.target_mm <= kTensionPitchDisableThresholdMm) {
        Reset();
        out.state = state_;
        return out;
    }
    const std::uint32_t now = in.now_ms;
    switch (state_) {
    case TensionAimState::Disabled: {
        state_ = TensionAimState::Moving;
        run_start_ms_ = now;
        last_ms_ = now;
        stable_ms_ = 0;
        settled_prev_ = false;
        const double raw_m = in.target_mm * 0.001;
        limit_clamped_ = raw_m < in.pitch_min - 1e-6 || raw_m > in.pitch_max + 1e-6;
        out.start_ramp = true;
        out.target_m = Clamp(raw_m, in.pitch_min, in.pitch_max);
        break;
    }
    case TensionAimState::Moving: {
        const std::uint32_t dt = now - last_ms_;
        last_ms_ = now;
        if (in.pitch_settled) {
            if (!settled_prev_) {
                settled_prev_ = true;
                stable_ms_ = 0;
            } else {
                stable_ms_ += dt;
            }
            if (stable_ms_ >= kTensionAimStableMs) {
                out.event = limit_clamped_ ? TensionAimEvent::LimitHit : TensionAimEvent::Reached;
                state_ = TensionAimState::Hold;
            }
        } else {
            settled_prev_ = false;
            stable_ms_ = 0;
        }
        if (state_ == TensionAimState::Moving &&
            now - run_start_ms_ >= kTensionAimTotalTimeoutMs) {
            out.stop_hold = true;
            out.event = TensionAimEvent::Stopped;
            state_ = TensionAimState::Hold;
        }
        break;
    }
    case TensionAimState::Hold:
        break;
    }
    out.state = state_;
    return out;
}
}

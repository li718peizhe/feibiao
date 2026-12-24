#include "tension_aim.hpp"
#include <cmath>

namespace dart {
namespace {
bool AtSoftLimit(double pitch_pos, double pitch_min, double pitch_max, double err) {
    if (err < 0.0) { return pitch_pos >= pitch_max - kPitchTolerance; }
    if (err > 0.0) { return pitch_pos <= pitch_min + kPitchTolerance; }
    return false;
}

double ObservedForce(const TensionAimInput &in) {
    return 0.5 * (in.force_left_n + in.force_right_n);
}
}

bool TensionGateOk(const TensionGateInput &in) {
    return in.pitch_installed && in.pitch_homed && !in.pitch_homing &&
        in.mode == Mode::Manual && in.group == ManualGroup::Aim && in.pitch_rate == 0.0 &&
        in.latch_state == LatchState::Latched && !in.sequence_busy && !in.slider_must_hold &&
        in.fault == SafetyFault::None && !in.estop && !in.match_override &&
        !in.leave_manual && in.remote_online &&
        in.target_n > 0.0 && in.gain_m_per_n > 0.0;
}

void TensionArmOnSeqChange(bool &armed, std::uint32_t &applied_seq,
                           std::uint32_t new_seq, double target_n) {
    if (new_seq == applied_seq) { return; }
    applied_seq = new_seq;
    armed = target_n > 0.0;
}

bool TensionArmAllow(bool &armed, bool gate_ok) {
    if (!gate_ok) { armed = false; }
    return gate_ok && armed;
}

void TensionAim::Reset() {
    state_ = TensionAimState::Disabled;
    confirm_phase_ = ConfirmPhase::Settle;
    last_ms_ = 0;
    run_start_ms_ = 0;
    last_sample_ms_ = 0;
    stable_ms_ = 0;
    unsettled_ms_ = 0;
    settled_prev_ = false;
    delay_start_ms_ = 0;
    last_left_samples_ = 0;
    last_right_samples_ = 0;
    sum_left_n_ = 0;
    sum_right_n_ = 0;
    frames_ = 0;
    obs_filt_ = 0;
    ema_init_ = false;
    refines_ = 0;
}

TensionAimOutput TensionAim::Update(const TensionAimInput &in) {
    TensionAimOutput out{};
    if (!in.allow || in.target_n <= 0.0 || in.gain_m_per_n <= 0.0) {
        Reset();
        out.state = state_;
        return out;
    }
    const std::uint32_t now = in.now_ms;
    if (state_ == TensionAimState::Disabled) {
        state_ = TensionAimState::Track;
        run_start_ms_ = now;
        last_ms_ = now;
        last_sample_ms_ = now;
        last_left_samples_ = in.left_samples;
        last_right_samples_ = in.right_samples;
        ema_init_ = false;
        obs_filt_ = 0;
        refines_ = 0;
        confirm_phase_ = ConfirmPhase::Settle;
    }
    const std::uint32_t dt = now - last_ms_;
    last_ms_ = now;
    switch (state_) {
    case TensionAimState::Disabled:
        break;
    case TensionAimState::Track:
        if (!in.left_valid || !in.right_valid || in.left_samples == 0 || in.right_samples == 0 ||
            in.left_age_ms > kTensionAimFreshMs || in.right_age_ms > kTensionAimFreshMs ||
            now - last_sample_ms_ > kTensionSampleTimeoutMs) {
            out.stop_hold = true;
            out.event = TensionAimEvent::SensorStale;
            state_ = TensionAimState::Hold;
        } else if (now - run_start_ms_ >= kTensionAimTotalTimeoutMs) {
            out.stop_hold = true;
            out.event = TensionAimEvent::Stopped;
            state_ = TensionAimState::Hold;
        } else if (in.left_samples != last_left_samples_ &&
                   in.right_samples != last_right_samples_) {
            last_left_samples_ = in.left_samples;
            last_right_samples_ = in.right_samples;
            last_sample_ms_ = now;
            const double obs = ObservedForce(in);
            if (!ema_init_) {
                obs_filt_ = obs;
                ema_init_ = true;
            } else {
                obs_filt_ += kTensionTrackEmaAlpha * (obs - obs_filt_);
            }
            const double err = in.target_n - obs_filt_;
            if (std::fabs(err) <= in.tolerance_n) {
                out.stop_hold = true;
                state_ = TensionAimState::Confirm;
                confirm_phase_ = ConfirmPhase::Settle;
                stable_ms_ = 0;
                unsettled_ms_ = 0;
                settled_prev_ = false;
                delay_start_ms_ = 0;
                sum_left_n_ = 0;
                sum_right_n_ = 0;
                frames_ = 0;
            } else if (AtSoftLimit(in.pitch_pos, in.pitch_min, in.pitch_max, err)) {
                out.stop_hold = true;
                out.event = TensionAimEvent::LimitHit;
                state_ = TensionAimState::Hold;
            } else {
                const double delta = Clamp(-in.gain_m_per_n * err, -kTensionTrackLeadM,
                                           kTensionTrackLeadM);
                const double desired = Clamp(in.pitch_pos + delta, in.pitch_min, in.pitch_max);
                const double speed = Clamp(std::fabs(err) * kTensionTrackSpeedPerN,
                                           kTensionTrackMinSpeed, kTensionPitchSpeed);
                out.track_target = true;
                out.target_m = desired;
                out.speed_mps = speed;
            }
        }
        break;
    case TensionAimState::Confirm:
        if (!in.left_valid || !in.right_valid || in.left_samples == 0 || in.right_samples == 0 ||
            in.left_age_ms > kTensionAimFreshMs || in.right_age_ms > kTensionAimFreshMs ||
            now - last_sample_ms_ > kTensionSampleTimeoutMs) {
            out.stop_hold = true;
            out.event = TensionAimEvent::SensorStale;
            state_ = TensionAimState::Hold;
        } else if (now - run_start_ms_ >= kTensionAimTotalTimeoutMs) {
            out.stop_hold = true;
            out.event = TensionAimEvent::Stopped;
            state_ = TensionAimState::Hold;
        } else {
            const bool new_pair = in.left_samples != last_left_samples_ &&
                in.right_samples != last_right_samples_;
            if (new_pair) {
                last_left_samples_ = in.left_samples;
                last_right_samples_ = in.right_samples;
                last_sample_ms_ = now;
            }
            if (confirm_phase_ == ConfirmPhase::Settle) {
                if (in.pitch_settled) {
                    if (!settled_prev_) {
                        settled_prev_ = true;
                        stable_ms_ = 0;
                    } else {
                        stable_ms_ += dt;
                    }
                    if (stable_ms_ >= kTensionAimStableMs) {
                        confirm_phase_ = ConfirmPhase::Delay;
                        delay_start_ms_ = now;
                    }
                } else {
                    settled_prev_ = false;
                    stable_ms_ = 0;
                    unsettled_ms_ += dt;
                    if (unsettled_ms_ > kTensionAimSettleTimeoutMs) {
                        out.stop_hold = true;
                        out.event = TensionAimEvent::Stopped;
                        state_ = TensionAimState::Hold;
                    }
                }
            } else if (confirm_phase_ == ConfirmPhase::Delay) {
                if (!in.pitch_settled) {
                    confirm_phase_ = ConfirmPhase::Settle;
                    settled_prev_ = false;
                    stable_ms_ = 0;
                    unsettled_ms_ += dt;
                    if (unsettled_ms_ > kTensionAimSettleTimeoutMs) {
                        out.stop_hold = true;
                        out.event = TensionAimEvent::Stopped;
                        state_ = TensionAimState::Hold;
                    }
                } else if (now - delay_start_ms_ >= kTensionConfirmDelayMs) {
                    confirm_phase_ = ConfirmPhase::Collect;
                    sum_left_n_ = 0;
                    sum_right_n_ = 0;
                    frames_ = 0;
                }
            } else if (new_pair) {
                sum_left_n_ += in.force_left_n;
                sum_right_n_ += in.force_right_n;
                ++frames_;
                if (frames_ >= kTensionConfirmFrames) {
                    const double obs_avg = 0.5 * (sum_left_n_ / frames_ + sum_right_n_ / frames_);
                    const double err = in.target_n - obs_avg;
                    if (std::fabs(err) <= in.tolerance_n) {
                        out.stop_hold = true;
                        out.event = TensionAimEvent::Reached;
                        state_ = TensionAimState::Hold;
                    } else if (AtSoftLimit(in.pitch_pos, in.pitch_min, in.pitch_max, err)) {
                        out.stop_hold = true;
                        out.event = TensionAimEvent::LimitHit;
                        state_ = TensionAimState::Hold;
                    } else if (refines_ < kTensionMaxRefines) {
                        ++refines_;
                        ema_init_ = false;
                        state_ = TensionAimState::Track;
                    } else {
                        out.stop_hold = true;
                        out.event = TensionAimEvent::Stopped;
                        state_ = TensionAimState::Hold;
                    }
                }
            }
        }
        break;
    case TensionAimState::Hold:
        break;
    }
    out.state = state_;
    return out;
}
}

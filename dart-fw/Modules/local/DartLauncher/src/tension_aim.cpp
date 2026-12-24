#include "tension_aim.hpp"
#include <cmath>

namespace dart {
void TensionAim::Reset() {
    state_ = TensionAimState::Disabled;
    last_ms_ = 0;
    run_start_ms_ = 0;
    stable_ms_ = 0;
    unsettled_ms_ = 0;
    settled_prev_ = false;
    delay_start_ms_ = 0;
    window_start_ms_ = 0;
    last_left_samples_ = 0;
    last_right_samples_ = 0;
    sum_left_n_ = 0;
    sum_right_n_ = 0;
    frames_ = 0;
    moves_ = 0;
}

void TensionAim::EnterWaitSettle(std::uint32_t now_ms) {
    state_ = TensionAimState::WaitSettle;
    last_ms_ = now_ms;
    stable_ms_ = 0;
    unsettled_ms_ = 0;
    settled_prev_ = false;
}

void TensionAim::ClearWindow(std::uint32_t now_ms, std::uint32_t left_samples,
                             std::uint32_t right_samples) {
    window_start_ms_ = now_ms;
    last_left_samples_ = left_samples;
    last_right_samples_ = right_samples;
    sum_left_n_ = 0;
    sum_right_n_ = 0;
    frames_ = 0;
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
        run_start_ms_ = now;
        EnterWaitSettle(now);
    }
    const std::uint32_t dt = now - last_ms_;
    last_ms_ = now;
    switch (state_) {
    case TensionAimState::Disabled:
        break;
    case TensionAimState::WaitSettle:
        if (in.pitch_settled) {
            // 第一次看到停稳只作为起点，之后连续保持满 100 ms 才进入延迟。
            if (!settled_prev_) {
                settled_prev_ = true;
                stable_ms_ = 0;
            } else {
                stable_ms_ += dt;
            }
            if (stable_ms_ >= kTensionAimStableMs) {
                delay_start_ms_ = now;
                state_ = TensionAimState::WaitDelay;
            }
        } else {
            settled_prev_ = false;
            stable_ms_ = 0;
            unsettled_ms_ += dt;
            if (unsettled_ms_ > kTensionAimSettleTimeoutMs) {
                out.event = TensionAimEvent::Stopped;
                state_ = TensionAimState::Hold;
            }
        }
        break;
    case TensionAimState::WaitDelay:
        if (!in.pitch_settled) {
            EnterWaitSettle(now);
        } else if (now - delay_start_ms_ >= kTensionAimDelayMs) {
            ClearWindow(now, in.left_samples, in.right_samples);
            state_ = TensionAimState::Collect;
        }
        break;
    case TensionAimState::Collect:
        if (!in.left_valid || !in.right_valid || in.left_samples == 0 || in.right_samples == 0 ||
            in.left_age_ms > kTensionAimFreshMs || in.right_age_ms > kTensionAimFreshMs) {
            out.event = TensionAimEvent::SensorStale;
            state_ = TensionAimState::Hold;
        } else if (now - window_start_ms_ > kTensionAimCollectTimeoutMs) {
            out.event = TensionAimEvent::SensorStale;
            state_ = TensionAimState::Hold;
        } else if (in.left_samples != last_left_samples_ &&
                   in.right_samples != last_right_samples_) {
            last_left_samples_ = in.left_samples;
            last_right_samples_ = in.right_samples;
            sum_left_n_ += in.force_left_n;
            sum_right_n_ += in.force_right_n;
            ++frames_;
            if (frames_ >= kTensionAimSampleFrames) {
                const double obs = 0.5 * (sum_left_n_ / frames_ + sum_right_n_ / frames_);
                const double err = in.target_n - obs;
                if (std::fabs(err) <= in.tolerance_n) {
                    out.event = TensionAimEvent::Reached;
                    state_ = TensionAimState::Hold;
                } else if (moves_ >= kTensionAimMaxMoves ||
                           now - run_start_ms_ >= kTensionAimTotalTimeoutMs) {
                    out.event = TensionAimEvent::Stopped;
                    state_ = TensionAimState::Hold;
                } else {
                    const double delta = Clamp(-in.gain_m_per_n * err, -kTensionAimMaxStepM,
                                               kTensionAimMaxStepM);
                    const double desired = Clamp(in.pitch_target + delta, in.pitch_min, in.pitch_max);
                    if (std::fabs(desired - in.pitch_target) < 1e-4) {
                        out.event = TensionAimEvent::LimitHit;
                        state_ = TensionAimState::Hold;
                    } else {
                        out.set_target = true;
                        out.target_m = desired;
                        ++moves_;
                        EnterWaitSettle(now);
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

#include "vision_aim.hpp"
#include <cmath>

namespace dart {
void VisionAim::Reset() {
    state_ = VisionAimState::Disabled;
    last_ms_ = 0;
    stable_ms_ = 0;
    unsettled_ms_ = 0;
    settled_prev_ = false;
    delay_start_ms_ = 0;
    delay_ms_ = 0;
    window_start_ms_ = 0;
    last_rx_ok_ = 0;
    sum_rad_ = 0;
    frames_ = 0;
    direction_ = VisionDirection::Center;
    moves_ = 0;
    unavailable_ms_ = 0;
    give_up_ = false;
    aligned_ = false;
}

void VisionAim::EnterWaitSettle(std::uint32_t now_ms) {
    state_ = VisionAimState::WaitSettle;
    last_ms_ = now_ms;
    stable_ms_ = 0;
    unsettled_ms_ = 0;
    settled_prev_ = false;
}

void VisionAim::ClearWindow(std::uint32_t now_ms, std::uint32_t rx_ok) {
    window_start_ms_ = now_ms;
    last_rx_ok_ = rx_ok;
    sum_rad_ = 0;
    frames_ = 0;
    direction_ = VisionDirection::Center;
}

VisionAimOutput VisionAim::Update(const VisionAimInput &in) {
    VisionAimOutput out{};
    if (!in.allow) {
        Reset();
        out.state = state_;
        out.aligned = aligned_;
        return out;
    }
    const std::uint32_t now = in.now_ms;
    if (state_ == VisionAimState::Disabled) { EnterWaitSettle(now); }
    const std::uint32_t dt = now - last_ms_;
    last_ms_ = now;
    if (!in.vision.online || !in.vision.has_target || in.vision.dir_sign_mismatch) {
        unavailable_ms_ += dt;
    } else {
        unavailable_ms_ = 0;
    }
    switch (state_) {
    case VisionAimState::Disabled:
        break;
    case VisionAimState::WaitSettle:
        if (in.yaw_settled) {
            // 第一次看到停稳只作为起点，之后连续保持满 100 ms 才进入延迟。
            if (!settled_prev_) {
                settled_prev_ = true;
                stable_ms_ = 0;
            } else {
                stable_ms_ += dt;
            }
            if (stable_ms_ >= kVisionAimSettleStableMs) {
                std::uint32_t delay = static_cast<std::uint32_t>(in.vision.frame.t_offset_ms) +
                    kVisionAimLatencyMarginMs;
                if (delay < kVisionAimMinDelayMs) { delay = kVisionAimMinDelayMs; }
                if (delay > kVisionAimMaxDelayMs) { delay = kVisionAimMaxDelayMs; }
                delay_ms_ = delay;
                delay_start_ms_ = now;
                state_ = VisionAimState::WaitDelay;
            }
        } else {
            settled_prev_ = false;
            stable_ms_ = 0;
            unsettled_ms_ += dt;
            if (unsettled_ms_ > kVisionAimSettleTimeoutMs) {
                give_up_ = true;
                aligned_ = false;
                out.event = VisionAimEvent::Stopped;
                ClearWindow(now, in.vision.rx_ok);
                state_ = VisionAimState::Hold;
            }
        }
        break;
    case VisionAimState::WaitDelay:
        if (!in.yaw_settled) {
            EnterWaitSettle(now);
        } else if (now - delay_start_ms_ >= delay_ms_) {
            ClearWindow(now, in.vision.rx_ok);
            state_ = VisionAimState::Collect;
        }
        break;
    case VisionAimState::Collect:
        if (!in.vision.online || !in.vision.has_target || in.vision.dir_sign_mismatch) {
            EnterWaitSettle(now);
        } else if (now - window_start_ms_ > kVisionAimCollectTimeoutMs) {
            EnterWaitSettle(now);
        } else if (in.vision.rx_ok != last_rx_ok_) {
            last_rx_ok_ = in.vision.rx_ok;
            sum_rad_ += in.vision.frame.yaw_rad;
            ++frames_;
            direction_ = in.vision.frame.direction;
            if (frames_ >= kVisionAimFrames) {
                const double avg = sum_rad_ / static_cast<double>(frames_);
                if (std::fabs(avg) <= in.tolerance) {
                    if (direction_ == VisionDirection::Center) {
                        if (!aligned_) { out.event = VisionAimEvent::Aligned; }
                        aligned_ = true;
                        give_up_ = false;
                    } else {
                        aligned_ = false;
                    }
                    moves_ = 0;
                    ClearWindow(now, in.vision.rx_ok);
                    state_ = VisionAimState::Hold;
                } else if (in.gain == 0.0) {
                    aligned_ = false;
                    out.event = VisionAimEvent::Uncalibrated;
                    ClearWindow(now, in.vision.rx_ok);
                    state_ = VisionAimState::Hold;
                } else if (moves_ >= kVisionAimMaxMoves) {
                    aligned_ = false;
                    give_up_ = true;
                    out.event = VisionAimEvent::Stopped;
                    ClearWindow(now, in.vision.rx_ok);
                    state_ = VisionAimState::Hold;
                } else {
                    const double step = Clamp(avg, -kVisionAimMaxStepRad, kVisionAimMaxStepRad);
                    const double desired = Clamp(in.yaw_target + in.gain * step, in.yaw_min, in.yaw_max);
                    if (std::fabs(desired - in.yaw_target) < 1e-6) {
                        aligned_ = false;
                        give_up_ = true;
                        out.event = VisionAimEvent::Stopped;
                        ClearWindow(now, in.vision.rx_ok);
                        state_ = VisionAimState::Hold;
                    } else {
                        out.set_target = true;
                        out.target_rad = desired;
                        ++moves_;
                        aligned_ = false;
                        EnterWaitSettle(now);
                    }
                }
            }
        }
        break;
    case VisionAimState::Hold:
        if (now - window_start_ms_ > kVisionAimCollectTimeoutMs) {
            ClearWindow(now, in.vision.rx_ok);
        }
        if (!in.vision.online || !in.vision.has_target || in.vision.dir_sign_mismatch) {
            ClearWindow(now, in.vision.rx_ok);
            break;
        }
        if (in.vision.rx_ok != last_rx_ok_) {
            last_rx_ok_ = in.vision.rx_ok;
            sum_rad_ += in.vision.frame.yaw_rad;
            ++frames_;
            direction_ = in.vision.frame.direction;
            if (frames_ >= kVisionAimFrames) {
                const double avg = sum_rad_ / static_cast<double>(frames_);
                const bool is_aligned = std::fabs(avg) <= in.tolerance &&
                    direction_ == VisionDirection::Center;
                if (is_aligned && !aligned_) { out.event = VisionAimEvent::Aligned; }
                aligned_ = is_aligned;
                ClearWindow(now, in.vision.rx_ok);
                if (std::fabs(avg) <= in.tolerance) {
                    moves_ = 0;
                } else if (in.gain != 0.0 && !give_up_ && std::fabs(avg) > kVisionAimReacquireRad) {
                    aligned_ = false;
                    moves_ = 0;
                    EnterWaitSettle(now);
                }
            }
        }
        break;
    }
    out.state = state_;
    out.aligned = aligned_;
    out.done = state_ == VisionAimState::Hold || in.gain == 0.0 || !in.vision.online ||
        unavailable_ms_ >= kVisionAimUnavailableGraceMs;
    return out;
}
}

// 拉力瞄准闭环（pitch 丝杠调皮筋预紧力）的纯逻辑状态机；不依赖 LibXR/HAL/FreeRTOS。
#pragma once
#include "dart_params.hpp"
#include "mode_logic.hpp"
#include "safety.hpp"
#include <cstdint>

namespace dart {
enum class TensionAimState : std::uint8_t { Disabled, Track, Confirm, Hold };
// 本拍边沿事件，仅供电控打稀疏日志，不参与安全或发射门控。
enum class TensionAimEvent : std::uint8_t { None, Reached, LimitHit, SensorStale, Stopped };

struct TensionAimInput {
    std::uint32_t now_ms = 0;       // C 板单调毫秒（无符号差值处理回绕）
    bool allow = false;             // 外部门控汇总（含单次武装）
    double target_n = 0;            // RuntimeParams.tension_target_n（0 关闭）
    double tolerance_n = 0;         // RuntimeParams.tension_aim_tolerance_n
    double gain_m_per_n = 0;        // RuntimeParams.tension_pitch_gain（0 冻结）
    double force_left_n = 0;        // 左侧拉力换算值 N
    double force_right_n = 0;       // 右侧拉力换算值 N
    bool left_valid = false;
    bool right_valid = false;
    std::uint32_t left_samples = 0;
    std::uint32_t right_samples = 0;
    std::uint32_t left_age_ms = 0;
    std::uint32_t right_age_ms = 0;
    bool pitch_settled = false;     // MotorAxis::Settled(kPitchTolerance, kPitchVelocityTolerance)
    double pitch_pos = 0;           // MotorAxis::Position()（m）
    double pitch_target = 0;        // MotorAxis::Target()（m）
    double pitch_min = 0;           // MotorAxis::Minimum()
    double pitch_max = 0;           // MotorAxis::Maximum()
};

struct TensionAimOutput {
    bool track_target = false;      // 为真时调用方执行 TrackRamp(target_m, speed_mps)
    double target_m = 0;
    double speed_mps = 0;
    bool stop_hold = false;         // 为真且 pitch_rate==0 时调用方 HoldPosition()
    TensionAimState state = TensionAimState::Disabled;
    TensionAimEvent event = TensionAimEvent::None;
};

// 拉力闭环外部门控汇总（与 launcher_hw 组合，纯逻辑可测）。
struct TensionGateInput {
    bool pitch_installed = false;
    bool pitch_homed = false;
    bool pitch_homing = false;
    Mode mode = Mode::Powerless;
    ManualGroup group = ManualGroup::Aim;
    double pitch_rate = 0;
    LatchState latch_state = LatchState::Unknown;
    bool sequence_busy = false;
    bool slider_must_hold = false;
    SafetyFault fault = SafetyFault::None;
    bool estop = false;
    bool match_override = false;
    bool leave_manual = false;
    bool remote_online = false;
    double target_n = 0;
    double gain_m_per_n = 0;
};
bool TensionGateOk(const TensionGateInput &in);
// 单次武装：写 48 的提交序号变化时按目标是否非零重设武装；门控不满足立即清武装。
void TensionArmOnSeqChange(bool &armed, std::uint32_t &applied_seq,
                           std::uint32_t new_seq, double target_n);
bool TensionArmAllow(bool &armed, bool gate_ok);

class TensionAim {
public:
    TensionAimOutput Update(const TensionAimInput &in);
    void Reset();
    TensionAimState State() const { return state_; }
private:
    enum class ConfirmPhase : std::uint8_t { Settle, Delay, Collect };
    TensionAimState state_ = TensionAimState::Disabled;
    ConfirmPhase confirm_phase_ = ConfirmPhase::Settle;
    std::uint32_t last_ms_ = 0;
    std::uint32_t run_start_ms_ = 0;
    std::uint32_t last_sample_ms_ = 0;
    std::uint32_t stable_ms_ = 0;
    std::uint32_t unsettled_ms_ = 0;
    bool settled_prev_ = false;
    std::uint32_t delay_start_ms_ = 0;
    std::uint32_t last_left_samples_ = 0, last_right_samples_ = 0;
    double sum_left_n_ = 0, sum_right_n_ = 0;
    std::uint32_t frames_ = 0;
    double obs_filt_ = 0;
    bool ema_init_ = false;
    std::uint32_t refines_ = 0;
};
}

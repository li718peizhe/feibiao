// 任务 5s：退膛空载 pitch 预紧位置定位的纯逻辑状态机；不依赖 LibXR/HAL/FreeRTOS。
#pragma once
#include "dart_params.hpp"
#include "mode_logic.hpp"
#include "safety.hpp"
#include <cstdint>

namespace dart {
enum class TensionAimState : std::uint8_t { Disabled, Moving, Hold };
// 本拍边沿事件，仅供电控打稀疏日志，不参与安全或发射门控。
enum class TensionAimEvent : std::uint8_t { None, Reached, LimitHit, Stopped };

struct TensionAimInput {
    std::uint32_t now_ms = 0;       // C 板单调毫秒（无符号差值处理回绕）
    bool allow = false;             // 外部门控汇总（含单次武装）
    double target_mm = kTensionPitchDisableMm; // 目标 pitch 位置 mm（<= -99 停止）
    bool pitch_settled = false;     // MotorAxis::Settled(kPitchTolerance, kPitchVelocityTolerance)
    double pitch_pos = 0;           // MotorAxis::Position()（m）
    double pitch_min = 0;           // MotorAxis::Minimum()
    double pitch_max = 0;           // MotorAxis::Maximum()
};

struct TensionAimOutput {
    bool start_ramp = false;        // 为真时调用方执行一次 RampTo(target_m, kTensionPitchSpeed)
    double target_m = 0;
    bool stop_hold = false;         // 为真且 pitch_rate==0 时调用方 HoldPosition()
    TensionAimState state = TensionAimState::Disabled;
    TensionAimEvent event = TensionAimEvent::None;
};

// 预紧定位外部门控汇总（与 launcher_hw 组合，纯逻辑可测）。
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
    double target_mm = kTensionPitchDisableMm;
};
bool TensionGateOk(const TensionGateInput &in);
// 单次武装：写 48 的提交序号变化时按目标是否为有效位置重设武装；门控不满足立即清武装。
void TensionArmOnSeqChange(bool &armed, std::uint32_t &applied_seq,
                           std::uint32_t new_seq, double target_mm);
bool TensionArmAllow(bool &armed, bool gate_ok);

class TensionAim {
public:
    TensionAimOutput Update(const TensionAimInput &in);
    void Reset();
    TensionAimState State() const { return state_; }
private:
    TensionAimState state_ = TensionAimState::Disabled;
    std::uint32_t last_ms_ = 0;
    std::uint32_t run_start_ms_ = 0;
    std::uint32_t stable_ms_ = 0;
    bool settled_prev_ = false;
    bool limit_clamped_ = false;
};
}

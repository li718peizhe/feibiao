// 拉力瞄准闭环（pitch 丝杠调皮筋预紧力）的纯逻辑状态机；不依赖 LibXR/HAL/FreeRTOS。
#pragma once
#include "dart_params.hpp"
#include <cstdint>

namespace dart {
enum class TensionAimState : std::uint8_t { Disabled, WaitSettle, WaitDelay, Collect, Hold };
// 本拍边沿事件，仅供电控打稀疏日志，不参与安全或发射门控。
enum class TensionAimEvent : std::uint8_t { None, Reached, LimitHit, SensorStale, Stopped };

struct TensionAimInput {
    std::uint32_t now_ms = 0;       // C 板单调毫秒（无符号差值处理回绕）
    bool allow = false;             // 外部门控汇总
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
    double pitch_target = 0;        // MotorAxis::Target()（m）
    double pitch_min = 0;           // MotorAxis::Minimum()
    double pitch_max = 0;           // MotorAxis::Maximum()
};

struct TensionAimOutput {
    bool set_target = false;        // 为真时调用方执行一次 RampTo(target_m, kTensionPitchSpeed)
    double target_m = 0;
    TensionAimState state = TensionAimState::Disabled;
    TensionAimEvent event = TensionAimEvent::None;
};

class TensionAim {
public:
    TensionAimOutput Update(const TensionAimInput &in);
    void Reset();
    TensionAimState State() const { return state_; }
private:
    void EnterWaitSettle(std::uint32_t now_ms);
    void ClearWindow(std::uint32_t now_ms, std::uint32_t left_samples, std::uint32_t right_samples);
    TensionAimState state_ = TensionAimState::Disabled;
    std::uint32_t last_ms_ = 0;
    std::uint32_t run_start_ms_ = 0;
    std::uint32_t stable_ms_ = 0, unsettled_ms_ = 0;
    bool settled_prev_ = false;
    std::uint32_t delay_start_ms_ = 0;
    std::uint32_t window_start_ms_ = 0;
    std::uint32_t last_left_samples_ = 0, last_right_samples_ = 0;
    double sum_left_n_ = 0, sum_right_n_ = 0;
    std::uint32_t frames_ = 0;
    std::uint32_t moves_ = 0;
};
}

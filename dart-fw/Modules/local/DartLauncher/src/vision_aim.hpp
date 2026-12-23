// 视觉 yaw 增量闭环瞄准的纯逻辑状态机；不依赖 LibXR/HAL/FreeRTOS。
#pragma once
#include "dart_params.hpp"
#include "vision_frame.hpp"
#include <cstdint>

namespace dart {
enum class VisionAimState : std::uint8_t { Disabled, WaitSettle, WaitDelay, Collect, Hold };
// 本拍边沿事件，仅供电控打稀疏日志，不参与安全或发射门控。
enum class VisionAimEvent : std::uint8_t { None, Uncalibrated, Aligned, Stopped };

struct VisionAimInput {
    VisionSnapshot vision{};    // host_port_.GetVisionSnapshot(now_ms)
    std::uint32_t now_ms = 0;   // C 板单调毫秒（无符号差值处理回绕）
    bool allow = false;         // 外部门控汇总
    bool yaw_settled = false;   // MotorAxis::Settled(kYawTolerance, kYawVelocityTolerance)
    double yaw_target = 0;      // MotorAxis::Target()（输出轴 rad）
    double yaw_min = 0;         // MotorAxis::Minimum()
    double yaw_max = 0;         // MotorAxis::Maximum()
    double gain = 0;            // RuntimeParams.vision_yaw_gain（有符号，输出轴 rad / 视觉 rad）
    double tolerance = 0;       // RuntimeParams.vision_aim_tolerance（视觉 rad）
};

struct VisionAimOutput {
    bool set_target = false;    // 为真时调用方执行一次 RampTo(target_rad, kVisionYawSpeed)
    double target_rad = 0;
    VisionAimState state = VisionAimState::Disabled;
    bool aligned = false;       // 仅信息/日志，不参与安全与发射门控
    VisionAimEvent event = VisionAimEvent::None; // 边沿日志事件（未标定/到位/停止）
    // 自动“瞄准”步视觉本轮是否结束：Hold、gain=0、离线立即为真；
    // 在线但无目标/符号矛盾连续满 kVisionAimUnavailableGraceMs 才为真；其余状态为假。
    bool done = false;
};

class VisionAim {
public:
    VisionAimOutput Update(const VisionAimInput &in);
    void Reset();
    VisionAimState State() const { return state_; }
    bool Aligned() const { return aligned_; }
private:
    void EnterWaitSettle(std::uint32_t now_ms);
    void ClearWindow(std::uint32_t now_ms, std::uint32_t rx_ok);
    VisionAimState state_ = VisionAimState::Disabled;
    std::uint32_t last_ms_ = 0;
    std::uint32_t stable_ms_ = 0, unsettled_ms_ = 0;
    bool settled_prev_ = false;
    std::uint32_t delay_start_ms_ = 0, delay_ms_ = 0;
    std::uint32_t window_start_ms_ = 0, last_rx_ok_ = 0;
    double sum_rad_ = 0;
    std::uint32_t frames_ = 0;
    VisionDirection direction_ = VisionDirection::Center;
    std::uint32_t moves_ = 0, unavailable_ms_ = 0;
    bool give_up_ = false, aligned_ = false;
};
}

#include "actuator_control.hpp"
#include <cmath>

namespace dart {
bool HostActuatorArbitrator::Allowed(const ActuatorGateContext &c) {
    return c.mode == Mode::Manual && c.state.remote_online && c.state.fault == SafetyFault::None &&
        !c.match_override && !c.estop && !c.sequence_busy && !c.any_axis_homing && c.host_active;
}
std::uint8_t HostActuatorArbitrator::ReleaseAll() {
    const auto old = leases_; leases_ = 0; return old;
}
std::uint8_t HostActuatorArbitrator::Preempt(const ModeCommand &cmd, const ActuatorGateContext &c) {
    if (!Allowed(c)) { return ReleaseAll(); }
    const auto old = leases_;
    if (cmd.arm_rate != 0) { leases_ &= ~1u; }
    if (cmd.lock_rate != 0) { leases_ &= ~2u; }
    if (cmd.crank_rate != 0) { leases_ &= ~4u; }
    return old & ~leases_;
}
ActuatorDecision HostActuatorArbitrator::Decide(const ActuatorCmdPayload &cmd, const ActuatorGateContext &c) {
    ActuatorDecision d;
    d.ack.target = cmd.target; d.ack.op = cmd.op;
    auto finish = [&](std::uint8_t status) {
        d.ack.status = status;
        d.ack.flags = leases_ | (!c.crank_calibrated ? 8u : 0u) | (!c.lock_calibrated ? 16u : 0u);
        return d;
    };
    if (!Allowed(c)) { ReleaseAll(); return finish(2); }
    if (cmd.target < 1 || cmd.target > 3 || cmd.op > 2) { return finish(3); }
    d.ack.applied_value = static_cast<float>(cmd.target == 1 ? c.arm_value : cmd.target == 2 ? c.lock_pulse : c.crank_pulse);
    if (cmd.op != 1) {
        leases_ &= ~(1u << (cmd.target - 1)); d.apply = true; return finish(0);
    }
    if ((cmd.target == 1 && !c.arm_installed) || (cmd.target == 3 && !c.crank_installed)) { return finish(1); }
    if (!std::isfinite(cmd.value) || !std::isfinite(cmd.speed)) { return finish(3); }
    const double lo = cmd.target == 1 ? kArmMin : cmd.target == 2 ? (c.lock_calibrated ? kLockPulseClosed : kLockRawPulseMin) : (c.crank_calibrated ? kCrankCalPulseMin : kCrankRawPulseMin);
    const double hi = cmd.target == 1 ? kArmMax : cmd.target == 2 ? (c.lock_calibrated ? kLockPulseOpen : kLockRawPulseMax) : (c.crank_calibrated ? kCrankCalPulseMax : kCrankRawPulseMax);
    const double eps = cmd.target == 1 ? 1e-5 : 0.0; // 容忍 float32 传输 -45°/+50° 边界时的舍入误差
    if (cmd.value < lo - eps || cmd.value > hi + eps) { return finish(3); }
    const double clamped = Clamp(static_cast<double>(cmd.value), lo, hi);
    if (cmd.target == 1 && (!c.arm_online || !c.arm_homed || !std::isfinite(c.arm_temp) || c.arm_temp > kArmBoostEndTemp)) { return finish(4); }
    if (cmd.target == 2 && cmd.value > c.lock_pulse && (!Safety::LockOpenAllowed(c.state) || Safety::SliderMustHold(c.state))) { return finish(4); }
    d.speed = cmd.target == 1 ? (cmd.speed == 0 ? kArmAutoSpeed : Clamp(cmd.speed, Radians(5), kArmAutoSpeed)) : (cmd.speed == 0 ? kCrankPulseRate : Clamp(cmd.speed, 20, 1000));
    leases_ |= 1u << (cmd.target - 1);
    d.ack.applied_value = static_cast<float>(clamped); d.apply = true; return finish(0);
}
}

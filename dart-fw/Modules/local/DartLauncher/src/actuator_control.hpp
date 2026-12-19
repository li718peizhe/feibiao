#pragma once
#include "host_protocol.hpp"
#include "mode_logic.hpp"
#include "safety.hpp"

namespace dart {
struct ActuatorGateContext {
    Mode mode = Mode::Powerless;
    SafetyState state{};
    bool match_override = false, estop = false, sequence_busy = false;
    bool any_axis_homing = false, host_active = false;
    bool arm_installed = kArmInstalled, crank_installed = kCrankInstalled;
    bool arm_online = false, arm_homed = false;
    bool crank_calibrated = kCrankServoCalibrated, lock_calibrated = kLockServoCalibrated;
    double arm_temp = 0, arm_value = 0, lock_pulse = 0, crank_pulse = 0;
};
struct ActuatorDecision {
    ActuatorAckPayload ack{};
    double speed = 0;
    bool apply = false;
};
class HostActuatorArbitrator {
public:
    ActuatorDecision Decide(const ActuatorCmdPayload &cmd, const ActuatorGateContext &ctx);
    std::uint8_t Preempt(const ModeCommand &cmd, const ActuatorGateContext &ctx);
    std::uint8_t ReleaseAll();
    std::uint8_t LeaseMask() const { return leases_; }
    bool HasLease(unsigned target) const { return target >= 1 && target <= 3 && (leases_ & (1u << (target - 1))); }
private:
    static bool Allowed(const ActuatorGateContext &ctx);
    std::uint8_t leases_ = 0;
};
}

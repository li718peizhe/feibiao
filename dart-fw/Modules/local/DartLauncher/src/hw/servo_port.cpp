// 舵机上电即输出安全初值，随后按目标限速。enabled=false 时不驱动 PWM。
#include "servo_port.hpp"
#include <cmath>
namespace dart {
ServoPort::ServoPort(LibXR::PWM &pwm, double initial, double offset, double direction,
                     bool enabled, bool configure_pwm)
    : pwm_(pwm), ramp_(kServoSpeed, initial), offset_(offset), direction_(direction),
      enabled_(enabled) {
    if (enabled_) {
        if (configure_pwm) {
            pwm_.SetConfig({static_cast<std::uint32_t>(kServoFrequency)});
        }
        pwm_.SetDutyCycle(static_cast<float>(ServoRamp::PulseUs(initial, offset_, direction_) / 20000.0));
        pwm_.Enable();
    }
}
void ServoPort::SetTarget(double angle, double speed) {
    if (enabled_) { ramp_.SetTarget(angle, speed); }
}
void ServoPort::Update(double dt) {
    if (!enabled_) { return; }
    const double pulse = ServoRamp::PulseUs(ramp_.Step(dt), offset_, direction_);
    pwm_.SetDutyCycle(static_cast<float>(pulse / 20000.0));
}
bool ServoPort::SetTargetPulseUs(double pulse_us, double speed_rad_s) {
    if (!enabled_ || !std::isfinite(pulse_us) || pulse_us < kServoPulseMin || pulse_us > kServoPulseMax) { return false; }
    return ramp_.SetTarget(ServoRamp::AngleFromPulseUs(pulse_us, offset_, direction_), speed_rad_s);
}
void ServoPort::HoldCurrent() { if (enabled_) { ramp_.SetTarget(ramp_.Value()); } }
}

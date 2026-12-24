// 无硬件主机回归：安全逻辑、PID、传动、回零、库存、模式与发射流程。
#include "dart_inventory.hpp"
#include "dart_params.hpp"
#include "buzzer_pattern.hpp"
#include "dbus_frame.hpp"
#include "dbus_framer.hpp"
#include "host_protocol.hpp"
#include "actuator_control.hpp"
#include "launch_sequence.hpp"
#include "magnet_guard.hpp"
#include "match_flow.hpp"
#include "mode_logic.hpp"
#include "motor_axis.hpp"
#include "pid.hpp"
#include "referee_tracker.hpp"
#include "rotor_counter.hpp"
#include "safety.hpp"
#include "servo_ramp.hpp"
#include "slider_pair.hpp"
#include "stall_guard.hpp"
#include "tension_modbus.hpp"
#include "tension_aim.hpp"
#include "tunable_params.hpp"
#include "vision_aim.hpp"
#include "vision_frame.hpp"
#include "yaw_geometry.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <vector>

using namespace dart;
namespace {
int checks = 0;
constexpr double kNan = std::numeric_limits<double>::quiet_NaN();

void Check(bool condition, const char *label) {
    ++checks;
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", label);
        std::exit(1);
    }
}

bool Near(double actual, double expected, double tolerance = 1e-9) {
    return std::fabs(actual - expected) <= tolerance;
}

class FakeIo : public LauncherIo {
public:
    FakeIo() {
        state.remote_online = true;
        state.motors_online = true;
        state.all_homed = true;
        state.slider_homed = true;
        state.latch_state = LatchState::Latched;
        state.aimed = true;
        state.slider = kSliderPark;
    }

    void Advance() {
        if (blocked || (press_blocked && press_mode)) {
            return;
        }
        if (!stopped) {
            const bool probing = Near(slider_target, kProbePosition) && slider_speed == kProbeSpeed;
            const bool pressing = press_mode && slider_target < hard_bottom;
            if (probing) {
                state.slider += Clamp(slider_target - state.slider,
                                      -slider_speed * 0.01, slider_speed * 0.01);
                slider_ticks = Near(state.slider, slider_target) ? 0 : 1;
            } else {
                if (slider_ticks > 0 && slider_speed == kPressSpeed) {
                    --slider_ticks;
                    state.slider += Clamp(slider_target - state.slider,
                                          -0.005, 0.005);
                    if (pressing && state.slider <= hard_bottom) {
                        state.slider = hard_bottom;
                        slider_ticks = 0;
                    } else if (slider_ticks == 0) {
                        state.slider = std::max(slider_target, hard_bottom);
                    }
                } else {
                    Move(state.slider, slider_target, slider_ticks);
                }
            }
            if (!arm_blocked) { Move(state.arm, arm_target, arm_ticks); }
        }
        Move(state.crank, crank_target, crank_ticks);
        Move(lock, lock_target, lock_ticks);
    }

    void SetSlider(double position, double speed = 0) override {
        slider_target = position;
        slider_speed = speed;
        if (speed != kPressSpeed) {
            press_mode = false;
        } else if (position < hard_bottom || position <= hard_bottom + kCockLift + 1e-9) {
            press_mode = true;
        } else {
            press_mode = false;
        }
        slider_ticks = speed == kPressSpeed ?
            std::max(3, static_cast<int>(std::ceil(std::fabs(position - state.slider) /
                                                   (speed * 0.01)))) : 3;
        ++slider_commands;
        stopped = false;
    }

    bool SliderAt(double position, double tolerance, double) const override {
        return slider_ticks == 0 && std::fabs(state.slider - position) < tolerance;
    }

    double SliderCurrent() const override {
        return slider_ticks > 0 ? (press_mode ? press_current : motion_current) :
            slider_target < hard_bottom && Near(state.slider, hard_bottom) ? bottom_current : slider_current;
    }

    void SetYaw(double angle) override { yaw = angle; }

    void SetPitch(double position) override { pitch = position; }

    bool Aimed() const override { return state.aimed; }

    void SetArm(double angle) override {
        arm_log.push_back(angle);
        arm_target = angle;
        arm_ticks = arm_move_ticks;
        stopped = false;
    }

    bool ArmAt(double angle) const override { return arm_ticks == 0 && Near(state.arm, angle); }

    void SetCrank(double angle, double speed = 0) override {
        crank_log.push_back(angle);
        crank_speed_log.push_back(speed);
        crank_target = angle;
        crank_ticks = 3;
    }

    bool CrankAt(double angle) const override {
        return crank_ticks == 0 && Near(state.crank, angle);
    }

    void SetLock(double angle) override {
        lock_target = angle;
        lock_ticks = 3;
        ++lock_commands;
        if (angle == kLockOpen && state.latch_state == LatchState::Latched &&
            Near(state.slider, kSliderPark)) {
            ++unlocks;
        }
    }

    bool LockAt(double angle) const override { return lock_ticks == 0 && Near(lock, angle); }

    void RecordLatched(LatchState value) override { state.latch_state = value; }

    void SetMagnet(bool enabled) override {
        magnet_log.push_back(enabled);
        magnet = enabled;
        ++magnet_commands;
    }

    SafetyState State() const override { return state; }

    void StopMotors(bool hold_slider) override {
        stopped = true;
        hold_requested = hold_slider;
        ++stops;
        if (hold_slider) {
            slider_target = state.slider;
            ++hold_stops;
        }
    }

    SafetyState state;
    std::vector<double> arm_log, crank_log, crank_speed_log;
    std::vector<bool> magnet_log;
    double slider_target = kSliderPark;
    double arm_target = 0;
    double crank_target = 0;
    double lock = 0;
    double lock_target = 0;
    double slider_speed = 0;
    double slider_current = 0;
    double motion_current = 0;
    double press_current = kLatchCheckCurrent + 1;
    double hard_bottom = kCockBottom;
    double bottom_current = kSliderCurrentCap;
    double yaw = 0;
    double pitch = 0;
    int slider_ticks = 0;
    int arm_ticks = 0;
    int crank_ticks = 0;
    int lock_ticks = 0;
    int unlocks = 0;
    int lock_commands = 0;
    int stops = 0;
    int hold_stops = 0;
    int slider_commands = 0;
    int magnet_commands = 0;
    bool magnet = false;
    bool stopped = false;
    bool hold_requested = false;
    bool blocked = false;
    bool press_blocked = false;
    bool press_mode = false;
    bool arm_blocked = false;
    int arm_move_ticks = 3;

private:
    static void Move(double &value, double target, int &ticks) {
        if (ticks > 0) {
            --ticks;
            if (ticks == 0) {
                value = target;
            }
        }
    }
};

void TestPidAndParams() {
    Check(kSliderInstalled, "sliders are installed for stage 2e");
    Check(kPitchInstalled, "pitch is installed on CAN2 ID 3 since 2026-10-20");
    Check(Near(kPitchBottom, kPitchTop - kPitchTravel + 0.005, 1e-9) && kPitchBottom < kPitchTop, "pitch bottom keeps 5 mm from the far end");
    Check(Near(kPitchTopLimit, kPitchTop - 0.005, 1e-9) && kPitchTopLimit > kPitchBottom, "pitch top soft limit keeps 5 mm under the stop");
    Check(kYawInstalled, "yaw M2006 installed for dual-end homing");
    Check(kArmInstalled, "arm GM6020 is re-enabled after reload mechanism reinstall");
    Check(kArmZeroCounts < kEncoderRange && kArmMin < kFetchLeft && kFetchLeft < -kStandby && kStandby < kFetchRight &&
              kFetchRight < kArmMax,
          "arm zero is a single-turn count and fetch and standby angles sit inside the soft limits");
    Check(kArmCurrentCap <= 16384 && kArmStallCurrent < kArmCurrentCap &&
              kArmStallCurrent * 3.0 / 16384 < 0.90 &&
              kArmStallCurrent * 3.0 / 16384 * 0.741 < 0.86,
          "arm cap fits the 3 A command range and the stall guard stays under GM6020 continuous stall limits");
    Check(kArmCurrentCap * 3.0 / 16384 * 0.741 >= 2 * 0.263,
          "arm current cap gives at least twice the 0.26 Nm that could not turn the mounted arm (2026-11-11)");
    Check(Near(kArmSpeedGains.max_iout, kArmCurrentCap),
          "arm speed integral may use the whole current cap, so a stalled arm gets the full torque");
    Check(Near(kArmSpeedGains.max_out, kArmCurrentCap) && kArmSpeedGains.kp <= 150 && kArmSpeed <= 2,
          "arm speed gains are sized for the mounted arm (2026-11-12)");
    Check(kArmHoldDeadband > 0 && kArmHoldDeadband < kArmJogLead && kArmHoldDeadband < kServoTolerance &&
              kArmApproachGain > 0 && kArmApproachGain <= kSoftLimitApproachGain &&
              kArmOverspeedRpm > 1 && kArmOverspeedBleedTime > 0,
          "arm jog lead, hold deadband and braking settings are consistent");
    Check(kArmBoostCurrent > kArmStallCurrent && kArmBoostCurrent <= kArmCurrentCap &&
              kArmBoostCurrent * 3.0 / 16384 >= 1.1,
          "a cool arm may hold more than the 1.06 A measured at the right fetch seat (2026-11-12)");
    Check(ArmStallLimit(25) == kArmBoostCurrent && ArmStallLimit(kArmBoostFullTemp) == kArmBoostCurrent &&
              ArmStallLimit(kArmBoostEndTemp) == kArmStallCurrent && ArmStallLimit(90) == kArmStallCurrent &&
              ArmStallLimit(kNan) == kArmStallCurrent && ArmStallLimit(-100) == kArmStallCurrent,
          "the arm stall limit derates to the continuous stall current when hot or unknown");
    bool derating = true;
    for (double temp = kArmBoostFullTemp; temp < kArmBoostEndTemp; temp += 0.5) {
        if (ArmStallLimit(temp + 0.5) > ArmStallLimit(temp)) { derating = false; }
    }
    Check(derating, "the arm stall limit never rises with temperature");
    Check(kCrankInstalled && kCrankServoCalibrated, "crank servo is re-enabled and calibrated after horn reinstall");
    Check(kMagnetInstalled, "the magnet relay is enabled for bench testing since 2026-11-11");
    Check(kMagnetOnLimit > kMagnetWait + kServoTimeout + 0.1,
          "the magnet on limit covers the release wait and the crank retract after it");
    Check(kAutoEnabled, "automatic mode is enabled for single shots");
    Check(kReloadInstalled, "automatic reload is enabled after arm and crank recalibration");
    Check(kLockServoCalibrated, "lock servo is calibrated for stage 2k");
    Check(kServoPulseMin <= kLockRawPulseMin && kLockRawPulseMin < kLockRawPulseMax &&
              kLockRawPulseMax <= kServoPulseMax, "raw lock travel is inside servo range");
    Check(kLockRawPulseMin < kLockBootPulseUs && kLockBootPulseUs < kLockRawPulseMax,
          "raw lock boot pulse stays inside the measured travel");
    Check(kLockBootPulseUs >= kServoPulseMin && kLockBootPulseUs <= kServoPulseMax,
          "raw lock boot pulse is within servo range");
    Check(kLockPulseRate > 0, "raw lock pulse rate is positive");
    Check(Near(ServoRamp::PulseUs(kCrankRetracted, kCrankServoOffset, kCrankServoDirection), kCrankPulseRetracted, 1e-6) &&
              Near(ServoRamp::PulseUs(kCrankFetchLeft, kCrankServoOffset, kCrankServoDirection), kCrankPulseFetchLeft, 1e-6) &&
              Near(ServoRamp::PulseUs(kCrankFetchRight, kCrankServoOffset, kCrankServoDirection), kCrankPulseFetchRight, 1e-6) &&
              Near(ServoRamp::PulseUs(kCrankSeat, kCrankServoOffset, kCrankServoDirection), kCrankPulseSeat, 1e-6) &&
              Near(ServoRamp::PulseUs(kCrankManualMax, kCrankServoOffset, kCrankServoDirection), kCrankManualLimitPulse, 1e-6),
          "calibrated crank angles give the measured retract, fetch and load pulses");
    Check(Near(kCrankRetracted, 0) && kCrankFetchLeft > 0 && kCrankFetchLeft < kCrankManualMax &&
              kCrankFetchRight > 0 && kCrankFetchRight < kCrankManualMax,
          "crank fetch angles sit between retracted and the manual limit");
    Check(Near(kCrankManualSpeed * (kServoPulseMax - kServoPulseMin) / kServoRange, kCrankPulseRate, 1e-9),
          "the manual crank moves as fast as the raw pulse mode did");
    Check(kServoPulseMin <= kCrankRawPulseMin && kCrankRawPulseMin < kCrankBootPulseUs &&
              kCrankBootPulseUs < kCrankRawPulseMax && kCrankRawPulseMax <= kServoPulseMax,
          "raw crank boot pulse sits inside the servo range");
    Check(Near(kCrankBootPulseUs, (kServoPulseMin + kServoPulseMax) / 2),
          "raw crank boot pulse is the TD-8130MG center");
    Check(kCrankPulseRate > 0, "raw crank pulse rate is positive");
    Check(kMagnetInstalled && kLoadCalibrated && kReloadInstalled,
          "load calibration parameters stay intact with automatic reload enabled");
    Check(kCrankSettleTime > 0 && kCrankSettleTime < kServoTimeout,
          "crank settle wait fits inside the crank step timeout");
    Check(kCockEnabled, "cocking is enabled after the lock servo has its own supply");
    Check(Near(kLatchSlider, -0.294, 1e-9), "latch slider follows measured geometry");
    Check(Near(kCockBottom, -0.2990, 1e-9) && Near(kCockPosition, -0.2975, 1e-9),
          "cock position follows the measured hard bottom");
    Check(Near(kTopGap, 0.110, 1e-9) && Near(kSliderTravel, 0.770, 1e-9) && Near(kProbePosition, -0.264, 1e-9), "geometry follows the top bumper");
    Check(Near(kCockPosition - kCockBottom, 0.0015, 1e-9), "cock position leaves 1.5 mm above hard bottom");
    Check(kCockPosition < kLatchSlider, "cock position is below latch position");
    Check(kCockPosition > kCockBottom, "cock position stays above hard bottom");
    Check(Near(kFireSliderMin, 0.361) && Near(kSliderPark, 0.366), "slider parks 4 mm below the bumper and fires from 361 mm");
    Check(kDecockTimeout > (kSliderPark - kCockPosition) / kLoadRiseSpeed,
          "decock timeout covers the slow rise with margin");
    Check(kLatchCheckRise > kLatchSlider - kCockPosition, "latch check rise clears the press depth");
    Check(kCockPosition > kSliderBottom + 0.05, "cock position keeps 50 mm from the slider bottom");
    Check(kLockRawPulseMin < kLockPulseClosed && kLockPulseClosed < kLockPulseOpen &&
              kLockPulseOpen < kLockRawPulseMax, "calibrated lock pulses stay inside the measured travel");
    Check(Near(ServoRamp::PulseUs(kLockClosed, kLockServoOffset, kLockServoDirection), kLockPulseClosed, 1e-6) &&
              Near(ServoRamp::PulseUs(kLockOpen, kLockServoOffset, kLockServoDirection), kLockPulseOpen, 1e-6),
          "calibrated lock pulses match the measured values");
    Check(std::abs(kSliderCurrentCap - 10326) <= 1, "slider current cap");
    Check(Near(kSliderLoadMargin, 0.9) && Near(kLoadMargin, 0.8), "only the slider load margin is raised");
    Check(std::abs(kYawCurrentCap - 2829) <= 1, "yaw current cap");
    Check(std::abs(kPitchCurrentCap - 1738) <= 1, "pitch current cap");
    Check(Near(kPitchScrewForce, 6000.0) && Near(kPitchScrewForce * kPitchLoadMargin, 2000.0, 1e-6) && Near(kLoadMargin, 0.8) && Near(kPitchHomeCurrentFraction, 0.5, 1e-9), "pitch uses a third of its 6000 N screw rating and homes at half of it");
    Check(Near(kPitchTopForce, 1000.0) && std::abs(static_cast<int>(kPitchCurrentCap * kPitchHomeCurrentFraction) - 869) <= 1, "pitch pushes its top stop with at most 1000 N");
    Check(Near(kPitchHomeStallTime, 1.0) && Near(kHomeStallTime, 0.2), "only the pitch waits longer to start homing");
    Check(Near(kPitchHomeSpeed, 0.005) && Near(kHomeSpeed, 0.01) && Near(kPitchHomeSeekLimit, kPitchTravel + 0.010, 1e-9) && kPitchHomeSeekLimit / kPitchHomeSpeed < kHomeTimeout, "pitch homes at half speed and gives up after its full travel before the home timeout");
    Pid pid({2, 0.5, 3, 10, 2});
    const std::array<double, 6> refs{{1, 2, -1, 10, 0, -10}};
    const std::array<double, 6> outputs{{5.5, 8.5, -10, 10, -10, -10}};
    for (std::size_t i = 0; i < refs.size(); ++i) {
        Check(Near(pid.Calc(refs[i], 0), outputs[i]), "PID Python golden output");
    }
    pid.Reset();
    Check(Near(pid.Calc(1, 0), 5.5), "PID reset");
    Check(pid.Calc(kNan, 0) == 0 && Near(pid.Calc(1, 0), 5.5), "PID invalid input clears state");
    Cascade cascade({0.5, 0, 0, 10, 0}, {2, 0.5, 0, 20, 5}, 20);
    Check(cascade.Update(10, 2, 1) == 7, "cascade truncation");
    Check(cascade.Update(10, 2, 1, 30) == 20, "cascade feedforward cap");
    Check(cascade.Update(kNan, 0, 0) == 0, "cascade invalid input");
    Check(kSliderSpeed.max_iout == kSliderCurrentCap && kPitchSpeed.max_out == kPitchCurrentCap,
          "current cap limits PID");
    Check(kArmMoveTolerance > 0 && kArmMoveTolerance < kArmHoldDeadband && kArmMoveCreep > 0 &&
              kArmMoveCreep < kArmAutoSpeed && kArmAutoSpeed <= kArmSpeed && kFetchArmTimeout > kArmTimeout,
          "automatic arm moves are slower than a full stick and stop inside the hold deadband");
    Check(kArmMoveStillBand > 0 && kArmMoveStillBand < kArmMoveTolerance && kArmMoveNear < kServoTolerance &&
              kArmMovePush > kArmMoveCreep && kArmMovePush <= kArmAutoSpeed &&
              kArmMoveSettleTime + kArmMovePushTime < kArmStallTime,
          "a stuck automatic move pushes harder for less than the stall guard time before it gives up");
    Check(kFetchGripTime > 0 && kCrankLiftSpeed > 0 && kCrankLiftSpeed < kServoSpeed &&
              kFetchMaxTemp <= kArmBoostFullTemp,
          "the fetch test grips, lifts slower than a normal crank move and starts only with the full hold current");
}

void TestGeometryAndServos() {
    RotorCounter rotor;
    Check(rotor.Update(8190) && rotor.Update(2) && rotor.Counts() == 8194, "positive rotor wrap");
    Check(rotor.Update(8189) && rotor.Counts() == 8189, "negative rotor wrap");
    rotor.Reset();
    Check(rotor.Update(1) && rotor.Update(8190) && rotor.Counts() == -2, "reverse rotor wrap");
    Check(Near(YawGeometry::Angle(YawGeometry::Slide(Radians(6))), Radians(6)), "yaw roundtrip");
    Check(Near(YawGeometry::Angle(YawGeometry::Slide(Radians(25))), kYawMax), "yaw clamp");
    ServoRamp servo(7);
    Check(servo.SetTarget(1) && Near(servo.Step(0.1), 0.7), "servo rate limiter");
    ServoRamp slow(7);
    Check(slow.SetTarget(1, 2) && Near(slow.Step(0.1), 0.2) && slow.SetTarget(0) && Near(slow.Step(0.1), 0),
          "a servo move can use its own slower speed and the next move goes back to the default");
    Check(Near(ServoRamp::PulseUs(0), 500) && Near(ServoRamp::PulseUs(kServoRange), 2500),
          "servo pulse endpoints");
    Check(Near(ServoRamp::PulseUs(0, Radians(270), -1), 2500) &&
              Near(ServoRamp::PulseUs(Radians(135), Radians(270), -1), 1500),
          "reverse servo applies direction before offset");
    Check(Near(ServoRamp::PulseUs(Radians(90)), 1166.6666666667, 1e-6),
          "forward servo uses 270 degree range");
    Check(Near(ServoRamp::PulseUs(Radians(-90)), 500) &&
              Near(ServoRamp::PulseUs(Radians(360)), 2500), "servo clamps pulse range");
    Check(servo.SetTarget(kServoRange) && Near(servo.Step(1), kServoRange),
          "servo ramp accepts full new range");
    Check(!servo.SetTarget(kNan), "servo rejects invalid target");
    SliderPair pair;
    Check(pair.SetTarget(1) && Near(pair.Target(), kSliderTop), "paired target soft limit");
    Check(pair.Update(0, 0.0049) && !pair.Update(0, 0.0051) && pair.Fault(),
          "slider mismatch fault");
}

AxisConfig SliderConfig() {
    return {kM3508Ratio / kBeltRadius * kEncoderRange / (2 * kPi),
            kSliderBottom, kSliderTop, kSliderTop, kSliderHomeSpeed, kHomeRetreat, 0.0002,
            1, kSliderCurrentCap, 16384, kSliderPos, kSliderSpeed};
}

void FinishHome(MotorAxis &axis) {
    axis.Feedback(12345, 0);
    Check(axis.StartHome(), "start home with feedback");
    for (int i = 0; i < 10000 && axis.State() == HomeState::Seeking; ++i) {
        axis.Feedback(12345, 0);
        Check(std::abs(axis.Update(0.001, true, true)) <= static_cast<int>(kSliderCurrentCap * 0.3),
              "home current cap");
    }
    Check(axis.State() == HomeState::Retreating && !axis.Homed(), "stall enters retreat");
    axis.Feedback(axis.PositionToCounts(axis.Target()), 0);
    Check(axis.Update(0.001, true, true) == 0 && axis.Homed(), "normal position loop completes retreat");
}

void TestAxis() {
    Check(kSliderTravel / kSliderHomeSpeed < kHomeTimeout / 2, "slider home fits half timeout");
    auto config = SliderConfig();
    MotorAxis default_limit(config);
    Check(default_limit.CurrentLimit() == static_cast<int>(config.current_limit * kHomeCurrentFraction),
          "unhomed axis defaults to the reduced current limit");
    config.home_current_fraction = 1.0;
    MotorAxis full_limit(config);
    Check(full_limit.CurrentLimit() == config.current_limit,
          "unhomed axis can use its full current limit");
    MotorAxis startup(SliderConfig());
    Check(startup.Update(0.001, true, false) == 0 && startup.State() == HomeState::Idle,
          "startup offline remains recoverable");
    startup.Feedback(0, 0);
    Check(startup.StartHome(), "startup axis accepts home after feedback");

    MotorAxis axis(SliderConfig());
    axis.Feedback(0, 0);
    Check(!axis.SetTarget(0.1), "unhomed axis rejects position target");
    Check(!axis.Jog(-0.01) && axis.Jog(0.01), "unhomed axis only jogs toward home");
    MotorAxis reversed(SliderConfig());
    reversed.Feedback(0, 0);
    Check(reversed.Jog(0.01) && !reversed.Jog(-0.01) && reversed.Update(0.001, true, true) == 0,
          "rejected reverse jog stops previous jog");

    // 没回零时点动堵转，速度环积分会涨满；松手后误差为 0，积分不会自己退，输出就一直顶在上限。
    MotorAxis wound(SliderConfig());
    wound.Feedback(0, 0);
    Check(wound.Jog(0.01), "unhomed axis jogs toward home");
    int stalled = 0;
    for (int i = 0; i < 200; ++i) {
        wound.Feedback(0, 0);
        stalled = wound.Update(0.001, true, true);
    }
    Check(stalled == wound.CurrentLimit(), "stalled unhomed jog reaches the current limit");
    Check(wound.Jog(0) && wound.Update(0.001, true, true) == 0,
          "unhomed jog release clears the wound-up speed integral");

    // 每条轴可以单独放宽判堵转的时间：pitch 满电流下起步慢，0.2 s 会在原地误判成顶到头。
    auto patient_config = SliderConfig();
    patient_config.home_stall_time = 1.0;
    MotorAxis patient(patient_config);
    patient.Feedback(12345, 0);
    Check(patient.StartHome(), "axis with its own stall time starts home");
    int patient_ticks = 0;
    for (; patient_ticks < 500; ++patient_ticks) {
        patient.Feedback(12345, 0);
        patient.Update(0.001, true, true);
    }
    Check(patient.State() == HomeState::Seeking, "axis still seeks before its own stall time");
    for (; patient_ticks < 1100 && patient.State() == HomeState::Seeking; ++patient_ticks) {
        patient.Feedback(12345, 0);
        patient.Update(0.001, true, true);
    }
    Check(patient.State() == HomeState::Retreating,
          "axis waits its own home stall time before taking the stop");

    // 寻端顶挡块保持 low_limit（pitch 为 869），后退远离挡块放开到正常上限 current_limit（pitch 为 1738）。
    auto retreat_config = SliderConfig();
    retreat_config.current_limit = kPitchCurrentCap;
    retreat_config.home_current_fraction = kPitchHomeCurrentFraction;
    retreat_config.home_stall_time = 0.05;
    retreat_config.position_gains = kPitchPos;
    retreat_config.speed_gains = kPitchSpeed;
    MotorAxis retreat_axis(retreat_config);
    retreat_axis.Feedback(12345, 0);
    Check(retreat_axis.StartHome(), "retreat limit axis starts home");
    const int pitch_low_limit = static_cast<int>(kPitchCurrentCap * kPitchHomeCurrentFraction);
    int max_seek_cmd = 0;
    for (int i = 0; i < 200 && retreat_axis.State() == HomeState::Seeking; ++i) {
        retreat_axis.Feedback(12345, 0);
        const int cmd = retreat_axis.Update(0.001, true, true);
        max_seek_cmd = std::max(max_seek_cmd, std::abs(cmd));
    }
    Check(retreat_axis.State() == HomeState::Retreating && max_seek_cmd == pitch_low_limit,
          "seeking caps at low_limit before entering retreat");
    int retreat_cmd = 0;
    for (int i = 0; i < 200; ++i) {
        retreat_axis.Feedback(12345, 0);
        retreat_cmd = retreat_axis.Update(0.001, true, true);
    }
    Check(std::abs(retreat_cmd) > pitch_low_limit && std::abs(retreat_cmd) == kPitchCurrentCap,
          "retreating away from stop uses full current_limit");
    retreat_axis.Feedback(retreat_axis.PositionToCounts(retreat_axis.Target()), 0);
    Check(retreat_axis.Update(0.001, true, true) == 0 && retreat_axis.Homed(),
          "retreat finishes homed once target reached");

    auto limited_config = SliderConfig();
    limited_config.home_seek_limit = 0.010;
    MotorAxis limited(limited_config);
    limited.Feedback(12345, 0);
    const bool limited_started = limited.StartHome();
    const double home_start = limited.Position();
    const double seek_step = limited_config.home_direction * kSliderHomeSpeed * limited_config.counts_per_unit * 0.001;
    const double seek_rpm = limited_config.home_direction * kSliderHomeSpeed * limited_config.counts_per_unit * 60 / kEncoderRange;
    double seek_counts = 12345;
    for (int i = 0; i < 300; ++i) {
        seek_counts += seek_step;
        limited.Feedback(seek_counts, seek_rpm);
        limited.Update(0.001, true, true);
    }
    Check(limited_started && Near(limited.Position() - home_start, 0.009, 1e-9) &&
              limited.State() == HomeState::Seeking && !limited.HomeOverrun(),
          "homing within its seek limit keeps seeking without an overrun");
    int overrun_command = 0;
    for (int i = 300; i < 400 && limited.State() == HomeState::Seeking; ++i) {
        seek_counts += seek_step;
        limited.Feedback(seek_counts, seek_rpm);
        overrun_command = limited.Update(0.001, true, true);
    }
    Check(limited.State() == HomeState::Failed && limited.HomeOverrun() && overrun_command == 0 &&
              limited.Position() - home_start > limited_config.home_seek_limit &&
              limited.Position() - home_start < 0.012,
          "homing that runs past its seek limit without a stall latches an overrun");
    limited.ClearFault();
    Check(!limited.HomeOverrun() && limited.State() == HomeState::Idle,
          "clearing a homing overrun returns the axis to idle");

    MotorAxis unlimited(SliderConfig());
    unlimited.Feedback(12345, 0);
    const bool unlimited_started = unlimited.StartHome();
    seek_counts = 12345;
    for (int i = 0; i < 401; ++i) {
        seek_counts += seek_step;
        unlimited.Feedback(seek_counts, seek_rpm);
        unlimited.Update(0.001, true, true);
    }
    Check(unlimited_started && unlimited.State() == HomeState::Seeking && !unlimited.HomeOverrun() &&
              unlimited.Position() - home_start > 0.012,
          "axes without a seek limit keep homing as before");

    auto release_config = SliderConfig();
    release_config.hold_on_release = true;
    MotorAxis release(release_config);
    FinishHome(release);
    release.Feedback(release.PositionToCounts(0.25), 0);
    release.Jog(0.05);
    release.Update(0.001, true, true);
    release.Jog(0);
    Check(Near(release.Target(), 0.25) && release.Settled(kPitchTolerance, kPitchVelocityTolerance),
          "jog release holds the release position and counts as settled");
    release.Feedback(release.PositionToCounts(0.252), 0);
    release.Jog(0);
    Check(Near(release.Target(), 0.25) && release.Update(0.001, true, true) < 0,
          "repeated zero jogs keep the first release target and pull back against drift");

    MotorAxis speed_release(SliderConfig());
    FinishHome(speed_release);
    speed_release.Feedback(speed_release.PositionToCounts(0.25), 0);
    speed_release.Jog(0.05);
    speed_release.Update(0.001, true, true);
    speed_release.Jog(0);
    Check(speed_release.Update(0.001, true, true) == 0 &&
              !speed_release.Settled(kPitchTolerance, kPitchVelocityTolerance),
          "axes without hold_on_release keep the old zero-speed jog release");

    MotorAxis unhomed_hold(SliderConfig());
    unhomed_hold.Feedback(0, 0);
    Check(!unhomed_hold.HoldPosition(), "unhomed axis refuses to hold its position");
    release.Feedback(release.PositionToCounts(kSliderTop + 0.001), 0);
    Check(release.HoldPosition() && Near(release.Target(), kSliderTop),
          "holding past a soft limit holds at the limit");

    FinishHome(axis);
    axis.Feedback(axis.PositionToCounts(kSliderPark), 0);
    Check(axis.SetTarget(kSliderPark), "homed axis accepts target");
    Check(axis.Update(0.001, true, false) == 0 && !axis.Homed() && axis.State() == HomeState::Idle,
          "homed axis becomes unhomed on offline");
    axis.Feedback(axis.PositionToCounts(kSliderPark), 0);
    Check(axis.StartHome(), "reconnected axis can rehome");

    MotorAxis lagged(SliderConfig());
    lagged.Feedback(12345, 0);
    Check(lagged.StartHome(), "lagged axis starts home");
    for (int i = 0; i < 10000 && lagged.State() == HomeState::Seeking; ++i) {
        lagged.Feedback(12345, 0);
        lagged.Update(0.001, true, true);
    }
    Check(lagged.State() == HomeState::Retreating, "lagged axis enters retreat");
    const double retreat_target = lagged.Target();
    double counts = lagged.PositionToCounts(lagged.Position());
    double rpm = 0;
    double peak_overshoot = 0;
    bool crossed_target = false;
    for (int i = 0; i < 2000 && lagged.State() == HomeState::Retreating; ++i) {
        lagged.Feedback(counts, rpm);
        const int command = lagged.Update(0.001, true, true);
        const double target_rpm = static_cast<double>(command) / lagged.CurrentLimit() * 600;
        rpm += (target_rpm - rpm) * 0.1;
        counts += rpm * kEncoderRange / 60 * 0.001;
        if (lagged.Position() <= retreat_target) {
            crossed_target = true;
        }
        if (crossed_target) {
            peak_overshoot = std::max(peak_overshoot, lagged.Position() - retreat_target);
        }
    }
    Check(lagged.State() == HomeState::Homed && peak_overshoot < 0.001,
          "position loop retreats with first-order motor lag");

    MotorAxis failed(SliderConfig());
    failed.MarkFault();
    Check(!failed.StartHome(), "failed axis rejects home");
    failed.ClearFault();
    Check(failed.State() == HomeState::Idle && failed.StartHome() == false,
          "clear fault waits for feedback");
}

void TestAxisHolding() {
    MotorAxis axis(SliderConfig());
    axis.Feedback(0, 0);
    Check(!axis.SetHolding(true), "unhomed axis rejects holding");
    FinishHome(axis);
    axis.Feedback(axis.PositionToCounts(0.1), 0);
    Check(axis.RampTo(0.2, 0.05), "ramp starts before hold");
    axis.Update(0.1, true, true);
    const double saved_target = axis.Target();
    Check(Near(saved_target, 0.105) && axis.SetHolding(true), "hold enters during ramp");
    for (int i = 0; i < 10; ++i) {
        Check(axis.Update(0.1, true, true) == 0 && Near(axis.Target(), saved_target),
              "holding freezes ramp at actual position");
    }
    axis.Feedback(axis.PositionToCounts(0.11), 0);
    Check(axis.SetHolding(true), "repeated holding preserves entry position");
    const int restoring = axis.Update(0.01, true, true);
    Check(restoring < 0 && std::abs(restoring) <= axis.CurrentLimit(),
          "hold restores entry position within current cap");
    axis.Feedback(axis.PositionToCounts(0.1), 0);
    Check(axis.SetHolding(false), "holding exits");
    axis.Update(0.1, true, true);
    Check(Near(axis.Target(), saved_target + 0.005), "ramp resumes saved rate and target");
    for (int i = 0; i < 30; ++i) {
        axis.Update(0.1, true, true);
        axis.Feedback(axis.PositionToCounts(axis.Target()), 0);
    }
    Check(Near(axis.Target(), 0.2) && axis.Settled(0.001, 0.01), "ramp reaches saved endpoint");

    axis.Feedback(axis.PositionToCounts(0.1), 0);
    Check(axis.SetTarget(0.25) && axis.SetHolding(true), "hold enters during direct target");
    Check(axis.Update(0.1, true, true) == 0 && Near(axis.Target(), 0.25),
          "direct target holds actual position and preserves destination");
    axis.Feedback(axis.PositionToCounts(0.12), 0);
    Check(axis.Update(0.1, true, true) < 0, "direct hold restores captured position");
    Check(axis.SetHolding(false) && axis.Update(0.1, true, true) > 0,
          "direct target resumes without reissue");
    axis.Feedback(axis.PositionToCounts(0.25), 0);
    Check(axis.Settled(0.001, 0.01), "direct target reaches original destination");
    Check(axis.SetHolding(true), "hold enters before offline");
    Check(axis.Update(0.001, true, false) == 0 && !axis.SetHolding(true),
          "offline clears hold and requires homing");
}

void TestSafety() {
    SafetyState held;
    held.slider_homed = true;
    held.slider = kSliderPark - 0.02;
    held.latch_state = LatchState::Unknown;
    Check(Safety::SliderMustHold(held), "unlatched supported slider must hold");
    held.latch_state = LatchState::Latched;
    Check(!Safety::SliderMustHold(held), "latched slider may stop");
    held.latch_state = LatchState::Latched;
    held.slider = kSliderPark;
    Check(!Safety::LockOpenAllowed(held), "parked latched lock cannot open");
    held.slider = kCockPosition;
    Check(!Safety::LockOpenAllowed(held), "latched lock at nominal cock position cannot open without bottom snapshot");
    held.at_bottom = true;
    Check(Safety::LockOpenAllowed(held), "bottom snapshot at nominal cock position may open lock");
    held.at_bottom = false;
    held.slider = kCockPosition + 0.0008;
    Check(!Safety::LockOpenAllowed(held), "latched lock above nominal cock position cannot open without bottom snapshot");
    held.at_bottom = true;
    Check(Safety::LockOpenAllowed(held), "bottom snapshot above nominal cock position may open lock");
    held.at_bottom = false;
    held.slider = kLatchSlider;
    Check(!Safety::LockOpenAllowed(held), "latch position alone cannot open lock");
    held.latch_state = LatchState::Released;
    held.slider = kSliderPark;
    Check(Safety::LockOpenAllowed(held), "released lock may open");

    SafetyState good;
    good.remote_online = true;
    good.motors_online = true;
    good.all_homed = true;
    good.latch_state = LatchState::Latched;
    good.seated = true;
    good.arm = kStandby;
    good.aimed = true;
    good.slider = kSliderPark;
    Check(Safety::FireBlocker(good) == SafetyFault::None, "valid launch snapshot");
    for (int side : {-1, 1}) {
        SafetyState low = good;
        low.held = true;
        low.held_side = low.supported_side = side;
        low.arm = side < 0 ? kFetchLeft : kFetchRight;
        low.crank = side < 0 ? kCrankFetchLeft : kCrankFetchRight;
        Check(Safety::FireBlocker(low) == SafetyFault::None,
              "a gripped dart supported at its own holder permits launch");
        low.supported_side = 0;
        Check(Safety::FireBlocker(low) == SafetyFault::CrankNotRetracted,
              "an unfinished grip cannot qualify for supported launch");
        low.supported_side = -side;
        Check(Safety::FireBlocker(low) == SafetyFault::CrankNotRetracted,
              "a supported dart must match its inventory source");
        low.supported_side = side;
        low.arm = side < 0 ? kFetchRight : kFetchLeft;
        Check(Safety::FireBlocker(low) == SafetyFault::CrankNotRetracted,
              "the arm must be at the source holder");
        low.arm = side < 0 ? kFetchLeft : kFetchRight;
        low.crank += 2 * kServoTolerance;
        Check(Safety::FireBlocker(low) == SafetyFault::CrankNotRetracted,
              "the crank must be at the source holder");
    }
    for (double slider : {0.370, 0.367, kSliderPark, kFireSliderMin}) {
        good.slider = slider;
        Check(Safety::FireBlocker(good) == SafetyFault::None,
              "slider at or above 361 mm allows launch through the top");
    }
    for (double slider : {kFireSliderMin - 0.0005, 0.355, kProbePosition, kCockPosition, kNan,
                          std::numeric_limits<double>::infinity(),
                          -std::numeric_limits<double>::infinity()}) {
        good.slider = slider;
        Check(Safety::FireBlocker(good) == SafetyFault::NotParked,
              "slider below 361 mm or nonfinite blocks launch");
    }
    good.slider = kSliderPark;
    good.latch_state = LatchState::Unknown;
    Check(Safety::FireBlocker(good) == SafetyFault::NotLatched, "unknown latch blocks launch");

    Safety standalone;
    Safety competition;
    for (double now : {0.0, kRefereeOfflineTime, kRefereeOfflineTime + 0.001}) {
        // 电机和遥控器始终新鲜，单独验证裁判系统缺席或超时的行为。
        standalone.RemoteFeedback(now);
        competition.RemoteFeedback(now);
        for (int index = 0; index < 5; ++index) {
            standalone.MotorFeedback(index, now);
            competition.MotorFeedback(index, now);
        }
        Check(standalone.Check(now, false) == SafetyFault::None,
              "standalone allows absent referee with fresh motors and remote");
        if (now == 0) {
            Check(competition.Check(now, true) == SafetyFault::RefereeOffline,
                  "competition requires first referee feedback");
            competition.RefereeFeedback(now);
        }
        Check(competition.Check(now, true) == (now <= kRefereeOfflineTime
                  ? SafetyFault::None : SafetyFault::RefereeOffline),
              "competition referee feedback expires only after one second");
    }

    good.latch_state = LatchState::Latched;
    good.competition = false;
    good.referee_online = false;
    good.gate_open = false;
    Check(Safety::FireBlocker(good) == SafetyFault::None,
          "standalone launch ignores absent referee and closed gate");
    good.competition = true;
    Check(Safety::FireBlocker(good) == SafetyFault::RefereeOffline,
          "competition launch blocks absent referee");
    good.referee_online = true;
    Check(Safety::FireBlocker(good) == SafetyFault::GateClosed,
          "competition launch requires open gate");
    good.gate_open = true;
    Check(Safety::FireBlocker(good) == SafetyFault::None,
          "competition launch allows fresh referee and open gate");
}

void TestMode() {
    ModeLogic mode(false);
    RemoteInput remote;
    RefereeInput referee;
    remote.online = true;
    remote.right = Switch::Middle;
    remote.left = Switch::Middle;
    remote.left_x = 0.5;
    remote.right_y = -0.25;
    const ModeCommand command = mode.Update(remote, referee, 0.001);
    Check(command.mode == Mode::Manual && Near(command.slider_rate, -0.20 / 0.95 * kManualSliderSpeed) &&
              Near(command.lock_rate, 0.45 / 0.95 * kServoSpeed),
          "manual slider and lock mapping");
    remote.online = false;
    Check(mode.Update(remote, referee, 0.001).mode == Mode::Powerless,
          "remote offline is powerless");
}

void RunSequence(LaunchSequence &sequence, FakeIo &io, double start = 0) {
    for (int i = 0; i < 20000 && sequence.Busy(); ++i) {
        io.Advance();
        sequence.Tick(start + i * 0.01);
    }
}

void TestManualInventory() {
    DartInventory inventory;
    Check(!inventory.Grip(1) && inventory.Fault(), "invalid grip marks inventory fault");
    inventory.ResetManual();
    Check(inventory.Remaining() == 1 && inventory.Seated() && !inventory.Held() &&
              !inventory.Has(DartLocation::RightHolder) && !inventory.Has(DartLocation::LeftHolder) &&
              inventory.HeldSide() == 0 && !inventory.Fault(),
          "manual inventory resets to one seated dart without holders or fault");
    Check(inventory.Fire() && inventory.Remaining() == 0, "manual shot empties inventory");
    inventory.Latched();
    Check(inventory.Seated() && inventory.Remaining() == 1, "manual latch restores seated dart");
    inventory.ResetFull();
    Check(inventory.Fire(), "full inventory fires seated dart");
    inventory.Latched();
    Check(!inventory.Seated() && inventory.Remaining() == 3,
          "automatic reload latch does not restore seated dart");
}

void TestLeaveManual() {
    ModeLogic logic;
    RemoteInput remote;
    RefereeInput referee;
    remote.online = true;
    remote.right = Switch::Middle;
    Check(!logic.Update(remote, referee, 0.01).leave_manual, "initial manual is not a departure");
    Check(!logic.Update(remote, referee, 0.01).leave_manual, "staying manual is not a departure");
    remote.right = Switch::Up;
    const auto automatic = logic.Update(remote, referee, 0.01);
    Check(automatic.mode == Mode::Automatic && automatic.leave_manual && !automatic.fire,
          "manual to automatic reports departure without firing");
    Check(!logic.Update(remote, referee, 0.01).leave_manual, "staying automatic is not a departure");
    remote.left = Switch::Up;
    Check(logic.Update(remote, referee, 0.01).fire, "automatic middle to up fires without referee");
    Check(!logic.Update(remote, referee, 0.01).fire, "held automatic switch does not repeat fire");
    remote.right = Switch::Middle;
    Check(!logic.Update(remote, referee, 0.01).leave_manual, "automatic to manual is not a departure");
    remote.right = Switch::Down;
    const auto powerless = logic.Update(remote, referee, 0.01);
    Check(powerless.mode == Mode::Powerless && powerless.leave_manual,
          "manual to powerless reports departure");
    Check(!logic.Update(remote, referee, 0.01).leave_manual, "staying powerless is not a departure");
}

void TestManualSingleShot() {
    FakeIo io;
    DartInventory inventory;
    inventory.ResetManual();
    LaunchSequence sequence(io, inventory);
    Check(sequence.CommandFire(), "manual single shot accepts ready launcher");
    RunSequence(sequence, io);
    Check(!sequence.Busy() && sequence.Fault() == SafetyFault::None && sequence.Shots() == 1 &&
              inventory.Remaining() == 0 && !inventory.Fault() && Near(io.lock_target, kLockOpen) &&
              io.state.latch_state == LatchState::Released && io.slider_commands == 0 &&
              io.arm_ticks == 0 && io.crank_ticks == 0,
          "manual single shot unlocks once and completes without reload or fault");
    Check(!sequence.CommandFire() && sequence.Fault() == SafetyFault::NotLatched,
          "manual second shot without cocking fails as not latched");

    for (LatchState latch : {LatchState::Released, LatchState::Unknown}) {
        FakeIo cock_io;
        cock_io.state.latch_state = latch;
        cock_io.state.slider = latch == LatchState::Released ? kCockPosition : kSliderPark;
        DartInventory cock_inventory;
        cock_inventory.ResetManual();
        Check(cock_inventory.Fire(), "manual cock test starts with empty inventory");
        LaunchSequence cock(cock_io, cock_inventory);
        Check(cock.CommandCock(), "manual inventory accepts cocking");
        RunSequence(cock, cock_io);
        Check(!cock.Busy() && cock.Fault() == SafetyFault::None &&
                  cock_io.state.latch_state == LatchState::Latched &&
                  Near(cock_io.state.slider, kSliderPark) && cock_inventory.Remaining() == 1 &&
                  cock_inventory.Seated() && !cock_inventory.Held(),
              "manual latch confirmation or low-current probe restores one dart");
        Check(std::string(cock.StepName()) == "空闲", "completed cocking immediately reports idle");
    }
}

void TestDecock() {
    FakeIo io;
    DartInventory inventory;
    LaunchSequence sequence(io, inventory);
    Check(sequence.CommandDecock(), "latched parked launcher accepts decocking");
    Check(!sequence.CommandDecock() && sequence.Fault() == SafetyFault::None,
          "busy decocking rejects another command without fault");
    std::vector<std::string> labels;
    std::uint32_t revision = 0;
    for (int tick = 0; tick < 20000 && sequence.Busy(); ++tick) {
        io.Advance();
        sequence.Tick(tick * 0.01);
        if (sequence.Revision() != revision) {
            revision = sequence.Revision();
            labels.emplace_back(sequence.StepName());
            switch (labels.size()) {
            case 1:
                Check(Near(io.slider_target, kProbePosition) && Near(io.slider_speed, 0) &&
                          io.lock_commands == 0,
                      "decock approaches probe position at default speed with jaws closed");
                break;
            case 2:
                Check(Near(io.slider_target, kPressSearchLimit) && Near(io.slider_speed, kPressSpeed) &&
                          io.lock_commands == 0 && !sequence.AtBottom(),
                      "decock presses slowly before opening jaws");
                break;
            case 3:
                Check(Near(io.state.slider, io.hard_bottom + kCockLift) && Near(io.lock_target, kLockOpen) &&
                          io.lock_commands == 1 && io.state.latch_state == LatchState::Released &&
                          sequence.AtBottom(),
                      "decock opens jaws only while slider supports the launcher");
                break;
            case 4:
                Check(Near(io.slider_target, kSliderPark) && Near(io.slider_speed, kLoadRiseSpeed) &&
                          io.LockAt(kLockOpen),
                      "decock rises to park slowly after jaws open");
                break;
            }
        }
    }
    const std::vector<std::string> expected{
        "退膛：滑块下到锁止位上方", "退膛：滑块慢压", "退膛：张开夹爪", "退膛：滑块慢慢回位"
    };
    Check(labels == expected, "decock executes exactly the four requested steps in order");
    Check(!sequence.Busy() && sequence.Fault() == SafetyFault::None &&
              io.state.latch_state == LatchState::Released && Near(io.state.slider, kSliderPark) &&
              sequence.Shots() == 0 && io.unlocks == 0,
          "decock finishes released and parked without firing or fault");
    Check(std::string(sequence.StepName()) == "空闲", "completed decock immediately reports idle");

    for (LatchState latch : {LatchState::Unknown, LatchState::Released}) {
        FakeIo rejected_io;
        rejected_io.state.latch_state = latch;
        DartInventory rejected_inventory;
        LaunchSequence rejected(rejected_io, rejected_inventory);
        Check(!rejected.CommandDecock() && !rejected.Busy() &&
                  rejected.Fault() == SafetyFault::None && rejected.Revision() == 0 &&
                  rejected_io.slider_commands == 0 && rejected_io.lock_commands == 0,
              "unknown or released launcher rejects decock without fault or queued steps");
    }
}

void TestBottomFinding() {
    for (double hard_bottom : {kCockBottom, kCockBottom + 0.015, kCockBottom - 0.020}) {
        FakeIo io;
        io.state.latch_state = LatchState::Released;
        io.hard_bottom = hard_bottom;
        DartInventory inventory;
        LaunchSequence sequence(io, inventory);
        Check(sequence.CommandCock(), "hard bottom variants accept cocking");
        bool saw_close = false;
        for (int tick = 0; tick < 2000 && sequence.Busy(); ++tick) {
            io.Advance();
            sequence.Tick(tick * 0.01);
            if (std::string(sequence.StepName()) == "上膛：锁止" && io.lock_ticks > 0) {
                saw_close = true;
                Check(sequence.AtBottom(), "lock closes only after bottom snapshot");
                Check(Near(io.slider_target, hard_bottom + kCockLift),
                          "lock target is measured bottom plus lift");
            }
        }
        Check(saw_close && !sequence.Busy() && sequence.Fault() == SafetyFault::None &&
                  io.state.latch_state == LatchState::Latched && Near(io.state.slider, kSliderPark),
              "hard bottom at nominal, high, and low positions ends latched");
    }

    FakeIo moving;
    moving.state.latch_state = LatchState::Released;
    moving.press_current = kBottomCurrent + 1;
    DartInventory moving_inventory;
    LaunchSequence moving_sequence(moving, moving_inventory);
    Check(moving_sequence.CommandCock(), "moving high-current press accepts cocking");
    bool continued_down = false;
    for (int tick = 0; tick < 2000 && moving_sequence.Busy(); ++tick) {
        moving.Advance();
        moving_sequence.Tick(tick * 0.01);
        if (std::string(moving_sequence.StepName()) == "上膛：滑块慢压" &&
            moving.state.slider > moving.hard_bottom + kBottomStill &&
            moving.state.slider < kProbePosition) {
            continued_down = true;
            Check(moving_sequence.Fault() == SafetyFault::None && !moving_sequence.AtBottom(),
                  "moving high current does not count as bottom");
            break;
        }
    }
    Check(continued_down, "current above bottom threshold while moving continues down");
    RunSequence(moving_sequence, moving, 20);

    FakeIo blocked;
    blocked.state.latch_state = LatchState::Released;
    blocked.hard_bottom = kProbePosition;
    blocked.press_current = kBottomCurrent;
    blocked.press_blocked = true;
    DartInventory blocked_inventory;
    LaunchSequence blocked_sequence(blocked, blocked_inventory);
    Check(blocked_sequence.CommandCock(), "blocked press accepts cocking");
    RunSequence(blocked_sequence, blocked);
    Check(blocked_sequence.Fault() == SafetyFault::PressBlocked && blocked.hold_requested &&
              blocked.lock_target != kLockClosed && !blocked_sequence.AtBottom(),
          "press blocked before minimum push holds slider without closing jaws");

    FakeIo no_bottom;
    no_bottom.state.latch_state = LatchState::Released;
    no_bottom.hard_bottom = kPressSearchLimit - 0.010;
    DartInventory no_bottom_inventory;
    LaunchSequence no_bottom_sequence(no_bottom, no_bottom_inventory);
    Check(no_bottom_sequence.CommandCock(), "no-bottom press accepts cocking");
    RunSequence(no_bottom_sequence, no_bottom);
    Check(no_bottom_sequence.Fault() == SafetyFault::NoBottom && no_bottom.hold_requested,
          "press reaching search limit without contact reports no bottom and holds");

    FakeIo reset_io;
    reset_io.state.latch_state = LatchState::Released;
    DartInventory reset_inventory;
    LaunchSequence reset_sequence(reset_io, reset_inventory);
    Check(reset_sequence.CommandCock(), "bottom snapshot reset test accepts cocking");
    bool reset_ready = false;
    for (int tick = 0; tick < 2000 && reset_sequence.Busy(); ++tick) {
        reset_io.Advance();
        reset_sequence.Tick(tick * 0.01);
        if (std::string(reset_sequence.StepName()) == "上膛：锁止" && reset_io.lock_ticks > 0) {
            reset_ready = true;
            break;
        }
    }
    Check(reset_ready && reset_sequence.AtBottom(), "bottom snapshot is true at measured lock position");
    reset_sequence.Reset();
    Check(!reset_sequence.AtBottom(), "reset clears bottom snapshot");

    FakeIo cancel_io;
    cancel_io.state.latch_state = LatchState::Released;
    DartInventory cancel_inventory;
    LaunchSequence cancel_sequence(cancel_io, cancel_inventory);
    Check(cancel_sequence.CommandCock(), "bottom snapshot cancel test accepts cocking");
    bool cancel_ready = false;
    for (int tick = 0; tick < 2000 && cancel_sequence.Busy(); ++tick) {
        cancel_io.Advance();
        cancel_sequence.Tick(tick * 0.01);
        if (std::string(cancel_sequence.StepName()) == "上膛：锁止" && cancel_io.lock_ticks > 0) {
            cancel_ready = true;
            break;
        }
    }
    Check(cancel_ready && cancel_sequence.AtBottom(), "cancel setup reaches measured lock position");
    cancel_sequence.Cancel();
    Check(!cancel_sequence.AtBottom(), "cancel clears bottom snapshot");

    FakeIo fault_io;
    fault_io.state.latch_state = LatchState::Released;
    DartInventory fault_inventory;
    LaunchSequence fault_sequence(fault_io, fault_inventory);
    Check(fault_sequence.CommandCock(), "bottom snapshot fault test accepts cocking");
    bool fault_ready = false;
    double fault_time = 0;
    for (int tick = 0; tick < 2000 && fault_sequence.Busy(); ++tick) {
        fault_io.Advance();
        fault_time = tick * 0.01;
        fault_sequence.Tick(fault_time);
        if (std::string(fault_sequence.StepName()) == "上膛：锁止" && fault_io.lock_ticks > 0) {
            fault_ready = true;
            break;
        }
    }
    Check(fault_ready && fault_sequence.AtBottom(), "fault setup reaches measured lock position");
    fault_io.state.fault = SafetyFault::SliderSync;
    fault_sequence.Tick(fault_time + 0.01);
    Check(fault_sequence.Fault() == SafetyFault::SliderSync && !fault_sequence.AtBottom(),
          "injected fault clears bottom snapshot");

    FakeIo load_io;
    load_io.state.latch_state = LatchState::Released;
    DartInventory load_inventory;
    Check(load_inventory.Fire(), "load bottom test starts with empty seated slot");
    LaunchSequence load_sequence(load_io, load_inventory);
    Check(load_sequence.CommandLoad(), "load bottom test accepts direct loading");
    int approaches = 0;
    int presses = 0;
    bool close_at_bottom = false;
    std::uint32_t load_revision = 0;
    for (int tick = 0; tick < 20000 && load_sequence.Busy(); ++tick) {
        load_io.Advance();
        load_sequence.Tick(tick * 0.01);
        if (load_sequence.Revision() != load_revision) {
            load_revision = load_sequence.Revision();
            const std::string step = load_sequence.StepName();
            if (step == "装填：滑块下到锁止位上方") {
                ++approaches;
                Check(Near(load_io.slider_target, kProbePosition) && Near(load_io.slider_speed, 0),
                      "load approaches probe position before each slow press");
            }
            if (step == "装填：滑块把发射机构带下去" || step == "装填：压下锁止") {
                ++presses;
                Check(Near(load_io.slider_target, kPressSearchLimit) &&
                          Near(load_io.slider_speed, kPressSpeed),
                      "load uses slow press search target for both descents");
            }
            if (step == "装填：锁止") {
                close_at_bottom = load_sequence.AtBottom();
            }
        }
    }
    Check(approaches == 2 && presses == 2 && close_at_bottom && !load_sequence.Busy() &&
              load_sequence.Fault() == SafetyFault::None && load_inventory.Seated() &&
              load_io.state.latch_state == LatchState::Latched,
          "load performs two approach-and-find-bottom pairs within step timeouts");
}

void TestLockSettle() {
    FakeIo io;
    io.state.latch_state = LatchState::Released;
    DartInventory inventory;
    LaunchSequence sequence(io, inventory);
    Check(sequence.CommandCock(), "lock settle test accepts cocking");
    sequence.Tick(0);
    sequence.Tick(0);
    Check(std::string(sequence.StepName()) == "上膛：张开夹爪" && io.lock_commands == 1,
          "cocking starts by opening the jaws");
    // 模拟斜坡立即到位，流程仍须等待舵机实际转动的余量。
    io.lock = io.lock_target;
    io.lock_ticks = 0;
    Check(io.LockAt(kLockOpen), "lock ramp reports arrival immediately");
    for (int i = 0; i < 60; ++i) {
        sequence.Tick(i * kLockSettleTime / 60);
        Check(std::string(sequence.StepName()) == "上膛：张开夹爪" && sequence.Busy() &&
                  io.slider_commands == 0 && Near(io.state.slider, kSliderPark),
              "cocking cannot press before the lock settle time");
    }
    sequence.Tick(kLockSettleTime - 0.001);
    Check(io.slider_commands == 0, "slider stays parked just before the lock settle boundary");
    sequence.Tick(kLockSettleTime);
    sequence.Tick(kLockSettleTime + 0.001);
    Check(std::string(sequence.StepName()) == "上膛：滑块下到锁止位上方" && io.slider_commands == 1 &&
              Near(io.slider_target, kProbePosition) && Near(io.slider_speed, 0) &&
              sequence.Fault() == SafetyFault::None,
          "cocking approaches probe position at default speed after the full lock settle time");
    for (int i = 1; i <= 2; ++i) {
        io.Advance();
        sequence.Tick(kLockSettleTime + 0.001 + i * 0.01);
        Check(std::string(sequence.StepName()) == "上膛：滑块下到锁止位上方" &&
                  io.slider_commands == 1,
              "cocking waits for approach arrival before pressing");
    }
    io.Advance();
    sequence.Tick(kLockSettleTime + 0.031);
    sequence.Tick(kLockSettleTime + 0.041);
    Check(std::string(sequence.StepName()) == "上膛：滑块慢压" && io.slider_commands == 2 &&
              Near(io.slider_target, kPressSearchLimit) && Near(io.slider_speed, kPressSpeed),
          "released cocking presses to cock position at the slow press speed");
    RunSequence(sequence, io, kLockSettleTime + 0.051);
    Check(!sequence.Busy() && sequence.Fault() == SafetyFault::None &&
              io.state.latch_state == LatchState::Latched && Near(io.state.slider, kSliderPark),
          "cocking completes after waiting for the lock servo");
}

void TestCrankSettle() {
    FakeIo io;
    io.state.crank = kCrankSeat;
    DartInventory inventory;
    inventory.ResetManual();
    LaunchSequence sequence(io, inventory);
    Check(sequence.CommandFire(), "crank settle test accepts a single shot with the crank out");
    sequence.Tick(0);
    sequence.Tick(0);
    Check(std::string(sequence.StepName()) == "发射：推杆收起" && Near(io.crank_target, 0) &&
              io.crank_ticks == 3,
          "single shot retracts an extended crank first");
    const std::uint32_t crank_revision = sequence.Revision();
    // FakeIo 的舵机 3 拍就到位，流程仍须等推杆舵机实际转动的余量。
    for (int i = 0; i < 3; ++i) {
        io.Advance();
    }
    Check(io.CrankAt(0), "crank ramp reports arrival after three ticks");
    for (int i = 0; i < 60; ++i) {
        sequence.Tick(i * kCrankSettleTime / 60);
        Check(std::string(sequence.StepName()) == "发射：推杆收起" && sequence.Busy() &&
                  sequence.Revision() == crank_revision && io.lock_commands == 0 &&
                  sequence.Fault() == SafetyFault::None,
              "crank step cannot finish before the crank settle time");
    }
    sequence.Tick(kCrankSettleTime - 0.001);
    Check(sequence.Revision() == crank_revision && io.lock_commands == 0,
          "crank step still waits just before the crank settle boundary");
    sequence.Tick(kCrankSettleTime + 0.001);
    sequence.Tick(kCrankSettleTime + 0.002);
    Check(std::string(sequence.StepName()) == "瞄准：等 yaw / pitch 到位" &&
              sequence.Revision() == crank_revision + 1 && sequence.Fault() == SafetyFault::None,
          "crank step finishes once the crank settle time has passed");
    RunSequence(sequence, io, kCrankSettleTime + 0.01);
    Check(!sequence.Busy() && sequence.Fault() == SafetyFault::None && sequence.Shots() == 1 &&
              io.unlocks == 1 && Near(io.state.crank, 0),
          "single shot fires after the crank has settled");
}

void TestProbeAndLatch() {
    Check(Near(kProbePosition, kLatchSlider + kProbeMargin) &&
              kProbeTimeout > (kSliderTop - kProbePosition) / kProbeSpeed + kLatchCheckHold,
          "probe timeout covers full travel and arrival hold");
    for (bool spike : {false, true}) {
        FakeIo moving;
        moving.state.latch_state = LatchState::Unknown;
        DartInventory moving_inventory;
        LaunchSequence moving_sequence(moving, moving_inventory);
        Check(moving_sequence.CommandCock(), "moving-current probe accepts cock");
        bool observed_probe = false;
        bool observed_return = false;
        double arrived = -1;
        for (int tick = 0; tick < 2000 && moving_sequence.Busy(); ++tick) {
            moving.Advance();
            moving.motion_current = !spike || tick == 100 ? kSliderCurrentCap : 0;
            const bool at_probe = moving.SliderAt(kLatchSlider + kProbeMargin,
                                                 kSliderTolerance, kSliderVelocityTolerance);
            if (observed_probe && at_probe && arrived < 0) {
                arrived = tick * 0.01;
            }
            moving_sequence.Tick(tick * 0.01);
            const std::string step = moving_sequence.StepName();
            if (step == "探测") {
                observed_probe = true;
                Check(moving.lock_commands == 0 && moving.slider_commands == 1 &&
                          Near(moving.slider_target, kLatchSlider + kProbeMargin),
                      "moving current cannot stop probe or command lock");
                if (arrived < 0 || tick * 0.01 - arrived < kLatchCheckHold - 1e-9) {
                    Check(moving.state.latch_state == LatchState::Unknown,
                          "probe stays unknown throughout motion and full hold");
                }
            }
            if (step == "探测：滑块回位") {
                observed_return = true;
                Check(moving.state.latch_state == LatchState::Latched,
                      "low hold current confirms latch before probe return");
            }
        }
        Check(observed_probe && observed_return && arrived >= 0 &&
                  !moving_sequence.Busy() && moving_sequence.Fault() == SafetyFault::None &&
                  moving.state.latch_state == LatchState::Latched &&
                  Near(moving.state.slider, kSliderPark) && moving.lock_commands == 0,
              "high or one-spike moving current returns latched without opening");
    }

    FakeIo contact;
    contact.state.latch_state = LatchState::Unknown;
    contact.hard_bottom = kCockBottom - 0.0008;
    DartInventory contact_inventory;
    LaunchSequence contact_sequence(contact, contact_inventory);
    Check(contact_sequence.CommandCock(), "contact probe accepts cock command");
    contact_sequence.Tick(0);
    contact_sequence.Tick(0.01);
    Check(Near(contact.slider_target, kLatchSlider + kProbeMargin) &&
              Near(contact.slider_speed, kProbeSpeed) && contact.lock_commands == 0,
          "probe descends at configured speed without moving lock");
    int tick = 2;
    double contact_arrived = -1;
    contact.slider_current = kLatchCheckCurrent + 1;
    for (; tick < 2000 && contact.state.latch_state == LatchState::Unknown; ++tick) {
        contact.Advance();
        if (contact.slider_ticks == 0 && contact_arrived < 0) {
            contact_arrived = tick * 0.01;
        }
        contact_sequence.Tick(tick * 0.01);
        Check(contact.lock_commands == 0 && contact.slider_commands == 1 &&
                  Near(contact.slider_target, kLatchSlider + kProbeMargin),
              "high hold probe waits without opening or stopping short");
    }
    Check(contact_arrived >= 0 && (tick - 1) * 0.01 - contact_arrived >= kLatchCheckHold - 1e-9 &&
              contact.state.latch_state == LatchState::Released &&
              Near(contact.state.slider, kLatchSlider + kProbeMargin),
          "probe records released only after full high-current arrival hold");
    contact.slider_current = 0;
    std::vector<std::string> cock_labels;
    bool observed_press = false;
    std::uint32_t revision = contact_sequence.Revision();
    for (; tick < 2000 && contact_sequence.Busy(); ++tick) {
        contact.Advance();
        contact_sequence.Tick(tick * 0.01);
        if (contact_sequence.Revision() != revision) {
            revision = contact_sequence.Revision();
            cock_labels.emplace_back(contact_sequence.StepName());
            if (std::string(contact_sequence.StepName()) == "上膛：滑块下到锁止位上方") {
                Check(Near(contact.slider_target, kProbePosition) && Near(contact.slider_speed, 0),
                      "probed cocking approaches probe position at default speed");
            }
            if (std::string(contact_sequence.StepName()) == "上膛：滑块慢压") {
                observed_press = true;
                Check(Near(contact.slider_target, kPressSearchLimit) && Near(contact.slider_speed, kPressSpeed),
                      "probed cocking presses from probe position at the slow press speed");
            }
        }
    }
    const std::array<const char *, 8> expected_cock{{
        "探测：张开夹爪", "上膛", "上膛：张开夹爪", "上膛：滑块下到锁止位上方", "上膛：滑块慢压",
        "上膛：锁止", "上膛：锁止确认", "上膛：滑块回位"
    }};
    Check(cock_labels.size() == expected_cock.size(), "released probe opens lock then retries cock");
    for (std::size_t i = 0; i < expected_cock.size(); ++i) {
        Check(cock_labels[i] == expected_cock[i], "probe cock follows required step order");
    }
    Check(observed_press && !contact_sequence.Busy() && contact_sequence.Fault() == SafetyFault::None &&
              contact.state.latch_state == LatchState::Latched && Near(contact.state.slider, kSliderPark),
          "probe contact cock completes with positive arrival error");

    FakeIo latch;
    latch.state.latch_state = LatchState::Released;
    latch.motion_current = kSliderCurrentCap;
    DartInventory latch_inventory;
    LaunchSequence latch_sequence(latch, latch_inventory);
    Check(latch_sequence.CommandCock(), "cock accepts with high moving current");
    double arrived = -1;
    double confirmed = -1;
    bool observed_close = false;
    for (int i = 0; i < 2000 && latch_sequence.Busy(); ++i) {
        latch.Advance();
        const double now = i * 0.01;
        latch_sequence.Tick(now);
        const std::string step = latch_sequence.StepName();
        if (step == "上膛：锁止" && latch.lock_ticks > 0) {
            observed_close = true;
            Check(latch.state.latch_state == LatchState::Unknown,
                  "close command records unknown before servo arrives");
        }
        if (step == "上膛：锁止确认" && latch.slider_ticks == 0) {
            if (arrived < 0) {
                arrived = now;
            }
            if (latch.state.latch_state == LatchState::Latched) {
                confirmed = now;
            } else {
                Check(latch.state.latch_state == LatchState::Unknown,
                      "latch stays unknown during low-current hold");
            }
        }
    }
    Check(observed_close && arrived >= 0 && confirmed - arrived >= kLatchCheckHold - 1e-9,
          "latch confirms only after full arrival hold");
    Check(!latch_sequence.Busy() && latch_sequence.Fault() == SafetyFault::None &&
              latch.state.latch_state == LatchState::Latched,
          "high current during rise does not fail latch check");

    for (double current : {kLatchCheckCurrent + 1, kNan}) {
        FakeIo failure;
        failure.state.latch_state = LatchState::Released;
        DartInventory failure_inventory;
        LaunchSequence failure_sequence(failure, failure_inventory);
        Check(failure_sequence.CommandCock(), "latch failure test accepts cock");
        double hold_start = -1;
        bool injected = false;
        for (int i = 0; i < 2000 && failure_sequence.Busy(); ++i) {
            failure.Advance();
            const double now = i * 0.01;
            if (std::string(failure_sequence.StepName()) == "上膛：锁止确认" &&
                failure.slider_ticks == 0) {
                if (hold_start < 0) {
                    hold_start = now;
                }
                if (now - hold_start >= 0.1) {
                    failure.slider_current = current;
                    injected = true;
                }
            }
            failure_sequence.Tick(now);
        }
        Check(injected && failure_sequence.Fault() == SafetyFault::LatchFailed &&
                  failure.state.latch_state == LatchState::Unknown && failure.hold_requested &&
                  Near(failure.slider_target, failure.state.slider),
              "high or invalid current inside hold fails unknown and holds current position");
    }

    FakeIo opening;
    DartInventory opening_inventory;
    opening_inventory.Fire();
    LaunchSequence opening_sequence(opening, opening_inventory);
    Check(opening_sequence.CommandLoad(), "load accepts before interrupted opening");
    // 装填先收推杆，推杆步骤至少等 kCrankSettleTime，张开夹爪那一步要过 1 s 才到。
    for (int i = 0; i < 200 && opening_sequence.Busy(); ++i) {
        opening.Advance();
        opening_sequence.Tick(i * 0.01);
        if (std::string(opening_sequence.StepName()) == "装填：张开夹爪") {
            Check(opening.lock_ticks > 0 && opening.state.latch_state == LatchState::Released,
                  "opening command records released before servo arrives");
            opening.state.fault = SafetyFault::SliderSync;
            opening_sequence.Tick((i + 1) * 0.01);
            break;
        }
    }
    Check(opening_sequence.Fault() == SafetyFault::SliderSync && opening.hold_requested,
          "fault during servo opening holds supported slider");

    for (bool seated : {true, false}) {
        FakeIo unknown_load;
        unknown_load.state.latch_state = LatchState::Unknown;
        DartInventory load_inventory;
        if (!seated) {
            load_inventory.Fire();
        }
        LaunchSequence load(unknown_load, load_inventory);
        Check(load.CommandLoad(), "unknown load accepts probe");
        load.Tick(0);
        Check(std::string(load.StepName()) == "探测" && unknown_load.lock_commands == 0,
              "unknown load probes first for seated and empty launcher");
        RunSequence(load, unknown_load, 0.01);
        Check(!load.Busy() && load.Fault() == SafetyFault::None && load_inventory.Seated(),
              "unknown load expands after probe result");
        Check(Near(unknown_load.state.slider, kSliderPark),
              "unknown load returns to park including already seated launcher");
    }

    for (double current : {kNan, std::numeric_limits<double>::infinity(),
                           -std::numeric_limits<double>::infinity(), 0.0, kLatchCheckCurrent + 1}) {
        FakeIo failure;
        failure.state.latch_state = LatchState::Unknown;
        failure.state.slider = kProbePosition;
        // 有限值用于两个方向的高低混合；非有限值在保持中途注入。
        failure.slider_current = current == 0 ? kLatchCheckCurrent + 1 : 0;
        DartInventory failure_inventory;
        LaunchSequence failed(failure, failure_inventory);
        Check(failed.CommandCock(), "invalid or mixed probe accepts cock");
        double arrived_at = -1;
        bool injected = false;
        for (int i = 0; i < 100 && failed.Busy(); ++i) {
            failure.Advance();
            const double now = i * 0.01;
            if (std::string(failed.StepName()) == "探测" && failure.slider_ticks == 0) {
                if (arrived_at < 0) {
                    arrived_at = now;
                }
                if (now - arrived_at >= 0.1) {
                    failure.slider_current = current;
                    injected = true;
                }
            }
            failed.Tick(now);
        }
        Check(injected && failed.Fault() == SafetyFault::ProbeFailed &&
                  failure.state.latch_state == LatchState::Unknown && failure.hold_requested &&
                  failure.hold_stops == 1 && Near(failure.slider_target, failure.state.slider) &&
                  failure.lock_commands == 0,
              "mixed or nonfinite arrival current fails unknown and holds without opening");
        Check(std::string(failed.StepName()) == "探测不出发射机构状态",
              "probe failure reports required Chinese reason");
    }

    for (int command = 0; command < 3; ++command) {
        for (double current : {0.0, kLatchCheckCurrent + 1}) {
            FakeIo probing;
            probing.state.latch_state = LatchState::Unknown;
            probing.state.slider = kSliderTop;
            probing.slider_current = current;
            DartInventory probing_inventory;
            if (command == 1) {
                Check(probing_inventory.Fire(), "load scenario leaves dart on magnet only");
            }
            LaunchSequence sequence(probing, probing_inventory);
            Check(command == 0 ? sequence.CommandCock() : command == 1 ? sequence.CommandLoad() :
                      sequence.CommandSalvo(4),
                  "unknown cock load and salvo accept probe");
            bool observed_probe = false;
            bool observed_cleanup = false;
            bool observed_load_descent = false;
            for (int i = 0; i < 20000 && sequence.Busy(); ++i) {
                if (probing.state.latch_state != LatchState::Unknown) {
                    probing.slider_current = 0;
                }
                probing.Advance();
                sequence.Tick(i * 0.01);
                const std::string step = sequence.StepName();
                if (step == "探测") {
                    observed_probe = true;
                    Check(probing.lock_commands == 0 && probing.slider_commands == 1 &&
                              Near(probing.slider_target, kProbePosition) &&
                              Near(probing.slider_speed, kProbeSpeed),
                          "unknown commands issue only probe slider target until classification");
                }
                if (step == (current == 0 ? "探测：滑块回位" : "探测：张开夹爪")) {
                    observed_cleanup = true;
                    Check(probing.state.latch_state == (current == 0 ? LatchState::Latched :
                                                                       LatchState::Released),
                          "probe normalizes mechanism before retrying original command");
                }
                if (step == "装填：滑块把发射机构带下去") {
                    observed_load_descent = true;
                    if (current != 0 && command == 1) {
                        Check(Near(probing.lock_target, kLockOpen) && probing.LockAt(kLockOpen),
                              "released unknown load opens closed jaws before pressing launcher");
                    }
                }
            }
            Check(observed_probe && observed_cleanup && !sequence.Busy() &&
                      sequence.Fault() == SafetyFault::None,
                  "unknown commands complete after low or high hold classification");
            if (command == 1) {
                Check(observed_load_descent && probing_inventory.Seated() &&
                          Near(probing.state.slider, kSliderPark),
                      "unknown load seats magnet dart and parks after probe cleanup");
            } else if (command == 2) {
                Check(sequence.Shots() == 4 && probing_inventory.Remaining() == 0,
                      "unknown salvo completes four shots after either probe result");
            }
        }
    }

    FakeIo drifting;
    drifting.state.latch_state = LatchState::Unknown;
    drifting.state.slider = kProbePosition;
    DartInventory drifting_inventory;
    LaunchSequence drift(drifting, drifting_inventory);
    Check(drift.CommandCock(), "probe hold restart accepts cock");
    double released_at = -1;
    for (int i = 0; i < 2000 && drift.Busy(); ++i) {
        drifting.Advance();
        if (i == 12) {
            drifting.state.slider = kProbePosition + 0.01;
            drifting.slider_ticks = 1;
            drifting.motion_current = kNan;
        } else if (i == 13) {
            drifting.state.slider = kProbePosition;
            drifting.slider_ticks = 0;
            drifting.slider_current = kLatchCheckCurrent + 1;
        }
        drift.Tick(i * 0.01);
        if (released_at < 0 && drifting.state.latch_state == LatchState::Released) {
            released_at = i * 0.01;
            drifting.slider_current = 0;
        }
        if (i >= 13 && i * 0.01 < 0.13 + kLatchCheckHold - 1e-9) {
            Check(drifting.state.latch_state == LatchState::Unknown && drifting.lock_commands == 0,
                  "leaving arrival range restarts hold and current classification");
        }
    }
    Check(released_at >= 0.13 + kLatchCheckHold - 1e-9 &&
              !drift.Busy() && drift.Fault() == SafetyFault::None &&
              drifting.state.latch_state == LatchState::Latched,
          "probe ignores moving nonfinite current and completes restarted high hold");

    for (bool parked : {false, true}) {
        FakeIo latched;
        latched.state.slider = parked ? kSliderPark : kProbePosition;
        DartInventory latched_inventory;
        LaunchSequence cock(latched, latched_inventory);
        Check(cock.CommandCock(), "known latched cock accepts expansion");
        RunSequence(cock, latched);
        Check(!cock.Busy() && cock.Fault() == SafetyFault::None && latched.lock_commands == 0 &&
                  latched.slider_commands == (parked ? 0 : 1) && Near(latched.state.slider, kSliderPark),
              "known latched cock only returns slider when not parked");
    }
}

void TestShotRecord() {
    {
        FakeIo io;
        io.state.latch_state = LatchState::Released;
        io.hard_bottom = kCockBottom - 0.018;
        io.state.pitch = -0.02512;
        io.slider_current = 6000;
        DartInventory inventory;
        inventory.ResetManual();
        LaunchSequence sequence(io, inventory);
        Check(sequence.LastShot().number == 0, "no shot record before the first shot");
        Check(sequence.CommandCock(), "shot record cock accepts a released launcher");
        for (int tick = 0; tick < 2000; ++tick) {
            io.Advance();
            sequence.Tick(tick * 0.01);
            if (std::string(sequence.StepName()) == "上膛：锁止确认") {
                io.slider_current = 1200;
            }
            if (!sequence.Busy()) {
                break;
            }
        }
        Check(sequence.Fault() == SafetyFault::None &&
                  io.state.latch_state == LatchState::Latched && sequence.LastShot().number == 0,
              "cocking alone does not add a shot record");
        Check(sequence.CommandFire(), "shot record fire accepts the latched launcher");
        bool observed_unlock = false;
        bool recorded_on_unlock = false;
        for (int tick = 0; tick < 2000; ++tick) {
            io.Advance();
            sequence.Tick(1000 + tick * 0.01);
            if (!observed_unlock && std::string(sequence.StepName()) == "发射：解锁") {
                observed_unlock = true;
                recorded_on_unlock = sequence.LastShot().number == 1;
            }
            if (!sequence.Busy()) {
                break;
            }
        }
        Check(recorded_on_unlock,
              "shot record is written on the tick the fire unlock opens the jaws");
        const ShotRecord &shot = sequence.LastShot();
        Check(shot.number == 1 && shot.source == LatchSource::Press &&
                  Near(shot.pitch, -0.02512) && Near(shot.bottom, io.hard_bottom) &&
                  Near(shot.hold_current, 6000, 1e-6) && Near(shot.check_current, 1200, 1e-6) &&
                  shot.wait > 800 && shot.wait < 1000.1 &&
                  sequence.Fault() == SafetyFault::None && sequence.Shots() == 1,
              "press shot record keeps pitch, bottom, hold and check currents and the latched wait");
    }
    {
        FakeIo io;
        io.state.latch_state = LatchState::Unknown;
        io.slider_current = 800;
        DartInventory inventory;
        inventory.ResetManual();
        LaunchSequence sequence(io, inventory);
        const bool cocked = sequence.CommandCock();
        RunSequence(sequence, io);
        const bool fired = sequence.CommandFire();
        RunSequence(sequence, io, 1000);
        Check(cocked && fired && sequence.Fault() == SafetyFault::None,
              "probe shot record cocks by probing and fires");
        const ShotRecord &shot = sequence.LastShot();
        Check(shot.number == 1 && shot.source == LatchSource::Probe &&
                  Near(shot.check_current, 800, 1e-6) && Near(shot.hold_current, 0) &&
                  Near(shot.bottom, 0) && shot.wait > 0,
              "probe-latched shot record has no press bottom and keeps the probe current");
    }
    {
        FakeIo io;
        DartInventory inventory;
        inventory.ResetManual();
        LaunchSequence sequence(io, inventory);
        const bool fired = sequence.CommandFire();
        RunSequence(sequence, io);
        Check(fired && sequence.LastShot().number == 1 &&
                  sequence.LastShot().source == LatchSource::None && Near(sequence.LastShot().wait, 0),
              "shot without a recorded latch reports no latch source");
        sequence.Reset();
        const std::uint32_t number_after_reset = sequence.LastShot().number;
        inventory.ResetManual();
        io.state.latch_state = LatchState::Latched;
        const bool again = sequence.CommandFire();
        RunSequence(sequence, io, 1000);
        Check(number_after_reset == 1 && again && sequence.LastShot().number == 2,
              "fault reset keeps the last shot record and shot numbers keep counting");
    }
    {
        FakeIo io;
        DartInventory inventory;
        LaunchSequence sequence(io, inventory);
        const bool decocked = sequence.CommandDecock();
        RunSequence(sequence, io);
        Check(decocked && sequence.Fault() == SafetyFault::None && sequence.LastShot().number == 0,
              "decock does not add a shot record");
    }
}

void TestAutomaticTwoShot() {
    FakeIo io;
    DartInventory inventory;
    inventory.ResetSeatedLeft();
    Check(inventory.Remaining() == 2 && inventory.Seated() && !inventory.Held() &&
              inventory.Has(DartLocation::LeftHolder) && !inventory.Has(DartLocation::RightHolder),
          "two-shot test starts with a seated dart and a left-holder dart");
    LaunchSequence sequence(io, inventory);
    Check(sequence.CommandSalvo(2), "two-shot test starts");
    RunSequence(sequence, io);
    Check(!sequence.Busy() && sequence.Fault() == SafetyFault::None && sequence.Shots() == 2 &&
              io.unlocks == 2 && inventory.Remaining() == 0,
          "one start fires both darts without another trigger");
}

void TestManualTwoShotSwitch() {
    ModeLogic logic;
    RemoteInput remote;
    RefereeInput referee;
    remote.online = true;
    remote.right = Switch::Up;
    remote.left = Switch::Middle;
    logic.Update(remote, referee, 0.01);
    Check(!logic.Update(remote, referee, 0.01).salvo, "middle position does not trigger a shot");
    remote.left = Switch::Down;
    Check(logic.Update(remote, referee, 0.01).salvo, "first middle-to-down movement triggers the flow");
    Check(!logic.Update(remote, referee, 0.01).salvo, "holding the switch does not trigger again");
    remote.left = Switch::Middle;
    remote.wheel = kNan;
    Check(!logic.Update(remote, referee, 0.01).salvo, "invalid remote input does not trigger a shot");
    remote.wheel = 0;
    logic.Update(remote, referee, 0.01);
    Check(!logic.Update(remote, referee, 0.01).salvo, "returning to middle only rearms the switch");
    remote.left = Switch::Down;
    Check(logic.Update(remote, referee, 0.01).salvo, "second middle-to-down movement triggers again");
}

void TestSequence() {
    FakeIo io;
    DartInventory inventory;
    LaunchSequence sequence(io, inventory);
    Check(sequence.CommandSalvo(4), "four shot salvo accepted");
    std::vector<std::string> labels;
    std::uint32_t revision = 0;
    int magnet_commands = 0;
    double magnet_started = -1;
    for (int tick = 0; tick < 20000 && sequence.Busy(); ++tick) {
        io.Advance();
        sequence.Tick(tick * 0.01);
        if (sequence.Revision() != revision) {
            if (magnet_started >= 0) {
                Check(tick * 0.01 - magnet_started > kMagnetWait,
                      "magnet action waits before the following step");
                magnet_started = -1;
            }
            revision = sequence.Revision();
            labels.emplace_back(sequence.StepName());
            if (labels.back().rfind("装填：摆臂回", 0) == 0) {
                Check(Near(io.arm_target, Radians(2.2)),
                      "loading moves the arm to the calibrated +2.5 deg seat angle");
            }
        }
        if (io.magnet_commands != magnet_commands) {
            magnet_commands = io.magnet_commands;
            magnet_started = tick * 0.01;
            if (!io.magnet) {
                Check(!inventory.Held(), "fetch commands magnet off before taking the dart");
                magnet_started = -1;
            } else {
                Check(io.magnet && inventory.Seated(),
                      "loading commands magnet on to release the dart");
            }
        }
        Check(sequence.Fault() == SafetyFault::None, "salvo has no fault");
    }
    Check(magnet_commands == 5, "four shot salvo performs three releases and two grips");
    // 三次装填均包含下放后停留、放镖和找底锁止。
    static constexpr std::array<const char *, 88> expected{{
        "第 1 发", "装填", "预取下一发", "发射准备", "发射：吸着的镖摆开",
        "瞄准：等 yaw / pitch 到位", "发射：解锁", "飞行",
        "第 2 发", "装填", "装填：推杆收起", "装填：摆臂回 +2.2°", "装填：滑块下到锁止位上方",
        "装填：滑块把发射机构带下去", "装填：张开夹爪", "装填：慢慢抬升到磁铁正下方",
        "装填：推杆下放", "装填：等待推杆压到位", "装填：磁铁通电消磁", "装填：推杆收起", "装填：滑块下到锁止位上方", "装填：压下锁止",
        "装填：锁止", "装填：锁止确认", "装填：滑块回位", "预取下一发",
        "取镖：磁铁断电吸持", "取镖：推杆收起", "取镖：摆到右侧镖座", "取镖：下探", "取镖：等磁铁吸稳",
        "发射准备", "瞄准：等 yaw / pitch 到位", "发射：解锁", "飞行", "取镖：抬起", "取镖：摆到待命位",
        "第 3 发", "装填", "装填：推杆收起", "装填：摆臂回 +2.2°", "装填：滑块下到锁止位上方",
        "装填：滑块把发射机构带下去", "装填：张开夹爪", "装填：慢慢抬升到磁铁正下方",
        "装填：推杆下放", "装填：等待推杆压到位", "装填：磁铁通电消磁", "装填：推杆收起", "装填：滑块下到锁止位上方", "装填：压下锁止",
        "装填：锁止", "装填：锁止确认", "装填：滑块回位", "预取下一发",
        "取镖：磁铁断电吸持", "取镖：推杆收起", "取镖：摆到左侧镖座", "取镖：下探", "取镖：等磁铁吸稳",
        "发射准备", "瞄准：等 yaw / pitch 到位", "发射：解锁", "飞行", "取镖：抬起", "取镖：摆到待命位",
        "第 4 发", "装填", "装填：推杆收起", "装填：摆臂回 +2.2°", "装填：滑块下到锁止位上方",
        "装填：滑块把发射机构带下去", "装填：张开夹爪", "装填：慢慢抬升到磁铁正下方",
        "装填：推杆下放", "装填：等待推杆压到位", "装填：磁铁通电消磁", "装填：推杆收起", "装填：滑块下到锁止位上方", "装填：压下锁止",
        "装填：锁止", "装填：锁止确认", "装填：滑块回位", "预取下一发",
        "发射准备", "瞄准：等 yaw / pitch 到位", "发射：解锁", "飞行"
    }};
    Check(labels.size() == expected.size(), "salvo completes without manual trigger waits");
    for (std::size_t i = 0; i < expected.size(); ++i) {
        Check(labels[i] == expected[i], "salvo matches every Python trace step");
    }
    Check(!sequence.Busy() && sequence.Shots() == 4 && inventory.Remaining() == 0,
          "four shot salvo completes");
    Check(io.unlocks == 4, "each shot unlocks after latch confirmation");

    FakeIo unknown_salvo_io;
    unknown_salvo_io.state.latch_state = LatchState::Unknown;
    DartInventory unknown_salvo_inventory;
    LaunchSequence unknown_salvo(unknown_salvo_io, unknown_salvo_inventory);
    Check(unknown_salvo.CommandSalvo(4), "unknown full salvo accepts cocking first");
    unknown_salvo.Tick(0);
    unknown_salvo.Tick(0.01);
    Check(std::string(unknown_salvo.StepName()) == "探测", "unknown salvo probes first");
    RunSequence(unknown_salvo, unknown_salvo_io, 0.02);
    Check(unknown_salvo.Fault() == SafetyFault::None && unknown_salvo.Shots() == 4 &&
              unknown_salvo_inventory.Remaining() == 0,
          "unknown full salvo cocks before firing");

    FakeIo park_current;
    DartInventory park_inventory;
    park_inventory.Fire();
    LaunchSequence park_sequence(park_current, park_inventory);
    Check(park_sequence.CommandLoad(), "load accepts for park current check");
    for (int tick = 0; tick < 20000 && park_sequence.Busy(); ++tick) {
        park_current.Advance();
        if (std::string(park_sequence.StepName()) == "装填：滑块回位") {
            park_current.slider_current = kSliderCurrentCap;
        }
        park_sequence.Tick(tick * 0.01);
    }
    Check(park_sequence.Fault() == SafetyFault::None && park_inventory.Seated(),
          "park return ignores normal acceleration current");

    FakeIo unknown;
    unknown.state.latch_state = LatchState::Unknown;
    unknown.state.slider = kSliderPark;
    DartInventory unknown_inventory;
    LaunchSequence cock(unknown, unknown_inventory);
    Check(cock.CommandCock(), "unknown cock accepted");
    cock.Tick(0);
    cock.Tick(0.01);
    Check(std::string(cock.StepName()) == "探测", "unknown starts with probe");
    RunSequence(cock, unknown, 0.02);
    Check(cock.Fault() == SafetyFault::None && unknown.state.latch_state == LatchState::Latched &&
              Near(unknown.state.slider, kSliderPark) && unknown.lock_commands == 0,
          "low-current probe confirms latch and returns without opening lock");

    FakeIo high;
    high.state.latch_state = LatchState::Released;
    high.state.slider = kCockPosition;
    high.slider_current = kLatchCheckCurrent + 1;
    DartInventory high_inventory;
    LaunchSequence high_sequence(high, high_inventory);
    high_sequence.CommandCock();
    for (int tick = 0; tick < 2000 && high_sequence.Busy(); ++tick) {
        high.Advance();
        high_sequence.Tick(tick * 0.01);
    }
    Check(high_sequence.Fault() == SafetyFault::LatchFailed && high.hold_requested &&
              high.state.latch_state == LatchState::Unknown,
          "high latch current fails and holds slider");

    FakeIo held;
    held.state.latch_state = LatchState::Released;
    held.state.slider = kCockPosition;
    held.blocked = true;
    DartInventory held_inventory;
    LaunchSequence timeout(held, held_inventory);
    timeout.CommandCock();
    timeout.Tick(0);
    timeout.Tick(0.01);
    timeout.Tick(kPressTimeout + 1);
    Check(timeout.Fault() == SafetyFault::Timeout && held.hold_requested,
          "timeout holds supported slider");

    FakeIo cancel_io;
    cancel_io.state.latch_state = LatchState::Unknown;
    cancel_io.state.slider = kCockPosition;
    DartInventory cancel_inventory;
    LaunchSequence cancelled(cancel_io, cancel_inventory);
    cancelled.CommandCock();
    cancelled.Cancel();
    Check(cancel_io.hold_requested, "cancel holds supported slider");

    FakeIo offline;
    offline.state.latch_state = LatchState::Unknown;
    offline.state.slider = kCockPosition;
    offline.state.remote_online = false;
    DartInventory offline_inventory;
    LaunchSequence offline_sequence(offline, offline_inventory);
    offline_sequence.CommandCock();
    offline_sequence.Tick(0);
    Check(offline_sequence.Fault() == SafetyFault::RemoteOffline && offline.hold_requested,
          "remote offline holds supported slider");

    FakeIo motor_offline;
    motor_offline.state.latch_state = LatchState::Unknown;
    motor_offline.state.slider = kCockPosition;
    motor_offline.state.motors_online = false;
    DartInventory motor_inventory;
    LaunchSequence motor_sequence(motor_offline, motor_inventory);
    motor_sequence.CommandCock();
    motor_sequence.Tick(0);
    Check(motor_sequence.Fault() == SafetyFault::MotorOffline && motor_offline.hold_requested,
          "motor offline holds supported slider");

    FakeIo locked_timeout;
    locked_timeout.blocked = true;
    DartInventory locked_inventory;
    locked_inventory.Fire();
    LaunchSequence locked_sequence(locked_timeout, locked_inventory);
    Check(locked_sequence.CommandLoad(), "locked load accepts before timeout");
    locked_sequence.Tick(0);
    locked_sequence.Tick(0.01);
    locked_sequence.Tick(kServoTimeout + 1);
    Check(locked_sequence.Fault() == SafetyFault::Timeout && !locked_timeout.hold_requested,
          "locked park timeout releases slider stop");

    FakeIo parked_cancel;
    DartInventory parked_inventory;
    LaunchSequence parked_sequence(parked_cancel, parked_inventory);
    parked_sequence.CommandCock();
    parked_sequence.Cancel();
    Check(parked_cancel.stops == 1 && !parked_cancel.hold_requested,
          "parked cancellation releases slider stop");

    FakeIo pause_io;
    DartInventory pause_inventory;
    LaunchSequence paused(pause_io, pause_inventory);
    Check(paused.CommandFire(), "fire accepts before pause");
    paused.Tick(0);
    paused.Tick(1, false);
    paused.Tick(100, false);
    Check(pause_io.stops == 0, "powerless pause does not stop motors");
    RunSequence(paused, pause_io, 100);
    Check(paused.Fault() == SafetyFault::None && paused.Shots() == 1,
          "paused aim resumes and fires");
}

// 放镖通电以后、推杆收起以前无力过：恢复时报故障，不接着收推杆；推杆收起以后无力照常恢复。
void TestReleasePause() {
    FakeIo io;
    DartInventory inventory;
    LaunchSequence sequence(io, inventory);
    Check(sequence.CommandSalvo(2), "two shot salvo accepted for the release pause");
    int tick = 0;
    for (; tick < 20000 && sequence.Busy() && !io.magnet; ++tick) {
        io.Advance();
        sequence.Tick(tick * 0.01);
    }
    Check(io.magnet && std::string(sequence.StepName()) == "装填：磁铁通电消磁",
          "the salvo reaches the release step");
    const double paused_at = tick * 0.01;
    sequence.Tick(paused_at, false);
    sequence.Tick(paused_at + 5, false);
    Check(sequence.Fault() == SafetyFault::None && sequence.Busy(),
          "powerless in the release window only pauses the sequence");
    const double crank_target = io.crank_target;
    io.Advance();
    sequence.Tick(paused_at + 5.01);
    Check(sequence.Fault() == SafetyFault::ReleaseInterrupted && !sequence.Busy() &&
              io.crank_target == crank_target,
          "resuming after powerless in the release window fails instead of retracting the crank");
    Check(std::string(Safety::Message(SafetyFault::ReleaseInterrupted)) == "放镖途中无力过，磁铁可能重新吸住镖",
          "the release interruption has a message");

    FakeIo later_io;
    DartInventory later_inventory;
    LaunchSequence later(later_io, later_inventory);
    Check(later.CommandSalvo(2), "two shot salvo accepted for a pause after the release");
    bool released = false;
    tick = 0;
    for (; tick < 20000 && later.Busy(); ++tick) {
        later_io.Advance();
        later.Tick(tick * 0.01);
        released = released || later_io.magnet;
        if (released && std::string(later.StepName()) == "装填：滑块下到锁止位上方") { break; }
    }
    Check(released && later.Busy(), "the salvo retracts the crank after the release");
    later.Tick(tick * 0.01 + 0.01, false);
    later.Tick(tick * 0.01 + 3, false);
    RunSequence(later, later_io, tick * 0.01 + 3.01);
    Check(later.Fault() == SafetyFault::None && later.Shots() == 2,
          "powerless after the crank has retracted resumes the salvo");
}

// 手工打包独立测试帧，通道顺序为右横、右纵、左横、左纵。
std::array<std::uint8_t, 18> DbusFrame(std::array<int, 4> channel,
                                     int right = 3, int left = 3, int wheel = 1024) {
    std::array<std::uint8_t, 18> frame{};
    for (int i = 0; i < 4; ++i) {
        for (int bit = 0; bit < 11; ++bit) {
            if ((channel[i] & (1 << bit)) != 0) {
                const int offset = i * 11 + bit;
                frame[offset / 8] |= static_cast<std::uint8_t>(1 << (offset % 8));
            }
        }
    }
    frame[5] |= static_cast<std::uint8_t>((right << 4) | (left << 6));
    frame[16] = static_cast<std::uint8_t>(wheel);
    frame[17] = static_cast<std::uint8_t>(wheel >> 8);
    return frame;
}

void TestDbus() {
    RemoteInput input;
    Check(ParseDbusFrame(DbusFrame({1024, 1024, 1024, 1024}), input), "DBUS neutral accepted");
    Check(input.online && input.right_x == 0 && input.right_y == 0 &&
          input.left_x == 0 && input.left_y == 0 && input.wheel == 0,
          "DBUS neutral channels zero");
    for (int i = 0; i < 4; ++i) {
        for (int raw : {364, 1684}) {
            std::array<int, 4> channels{{1024, 1024, 1024, 1024}};
            channels[i] = raw;
            Check(ParseDbusFrame(DbusFrame(channels), input), "DBUS full stick accepted");
            const std::array<double, 4> decoded{{input.right_x, input.right_y, input.left_x, input.left_y}};
            for (int j = 0; j < 4; ++j) {
                Check(decoded[j] == (i == j ? (raw == 364 ? -1 : 1) : 0),
                      "DBUS stick layout and signs");
            }
        }
        for (int raw : {363, 1685}) {
            std::array<int, 4> channels{{1024, 1024, 1024, 1024}};
            channels[i] = raw;
            input.wheel = 0.25;
            Check(!ParseDbusFrame(DbusFrame(channels), input), "DBUS invalid stick rejected");
            Check(input.wheel == 0.25, "DBUS rejected frame preserves output");
        }
    }
    const std::array<Switch, 3> expected{{Switch::Up, Switch::Down, Switch::Middle}};
    for (int right = 1; right <= 3; ++right) {
        for (int left = 1; left <= 3; ++left) {
            Check(ParseDbusFrame(DbusFrame({1024, 1024, 1024, 1024}, right, left), input),
                  "DBUS switches accepted");
            Check(input.right == expected[right - 1] && input.left == expected[left - 1],
                  "DBUS switches mapping");
        }
    }
    Check(!ParseDbusFrame(DbusFrame({1024, 1024, 1024, 1024}, 0, 3), input),
          "DBUS zero right switch rejected");
    Check(!ParseDbusFrame(DbusFrame({1024, 1024, 1024, 1024}, 3, 0), input),
          "DBUS zero left switch rejected");
    for (int wheel : {0, 363, 1685, 65535}) {
        Check(ParseDbusFrame(DbusFrame({1024, 1024, 1024, 1024}, 3, 3, wheel), input) &&
              input.wheel == 0, "DBUS absent or invalid wheel remains valid neutral");
    }
    for (int wheel : {364, 1684}) {
        Check(ParseDbusFrame(DbusFrame({1024, 1024, 1024, 1024}, 3, 3, wheel), input) &&
              input.wheel == (wheel == 364 ? -1 : 1), "DBUS wheel endpoints");
    }
}

// 模拟串口接收队列：按时刻投递字节，Poll 返回动作时取走或清空。
class FakeDbusQueue {
public:
    void FeedAt(std::uint32_t ms, const std::vector<std::uint8_t> &bytes) {
        // 相同时刻的多次投递按顺序累积，模拟 DMA 半满/全满分段。
        pending_.push_back({ms, bytes});
    }

    // 驱动到 end_ms，逐毫秒跑 DbusFramer，ReadFrame 时校验取走字节并记帧。
    void Run(std::uint32_t end_ms) {
        for (; now_ <= end_ms; ++now_) {
            for (const auto &item : pending_) {
                if (item.ms == now_) { queue_.insert(queue_.end(), item.bytes.begin(), item.bytes.end()); }
            }
            const auto action = framer_.Poll(now_, queue_.size());
            if (action == DbusAction::ReadFrame) {
                Check(queue_.size() == kDbusFrameSize, "framer reads exactly 18 bytes");
                std::array<std::uint8_t, kDbusFrameSize> frame{};
                std::copy(queue_.begin(), queue_.end(), frame.begin());
                frames_.push_back(frame);
                queue_.clear();
            } else if (action == DbusAction::Clear) {
                queue_.clear();
                ++clears_;
            }
        }
    }

    // 模拟轮询线程停摆：期间字节照常进入队列，但不调用 Poll。
    void SkipTo(std::uint32_t ms) {
        while (now_ < ms) {
            ++now_;
            for (const auto &item : pending_) {
                if (item.ms == now_) { queue_.insert(queue_.end(), item.bytes.begin(), item.bytes.end()); }
            }
        }
    }

    const std::vector<std::array<std::uint8_t, kDbusFrameSize>> &Frames() const { return frames_; }
    std::uint32_t Clears() const { return clears_; }

private:
    struct Feed { std::uint32_t ms; std::vector<std::uint8_t> bytes; };
    std::vector<Feed> pending_;
    std::vector<std::uint8_t> queue_;
    DbusFramer framer_;
    std::vector<std::array<std::uint8_t, kDbusFrameSize>> frames_;
    std::uint32_t clears_ = 0;
    std::uint32_t now_ = 0;
};

std::array<std::uint8_t, kDbusFrameSize> MarkerFrame(std::uint8_t tag) {
    std::array<std::uint8_t, kDbusFrameSize> frame{};
    frame[0] = tag;
    frame[17] = static_cast<std::uint8_t>(~tag);
    return frame;
}

void TestDbusFramer() {
    // 上电残留 7 字节：第一次空闲清空，下一帧完整读到且内容对齐。
    FakeDbusQueue residue;
    const auto residue_frame = MarkerFrame(0xA1);
    residue.FeedAt(0, std::vector<std::uint8_t>{1, 2, 3, 4, 5, 6, 7});
    residue.FeedAt(20, std::vector<std::uint8_t>(residue_frame.begin(), residue_frame.end()));
    residue.Run(60);
    Check(residue.Clears() == 1 && residue.Frames().size() == 1 &&
              residue.Frames()[0] == residue_frame,
          "residual bytes clear and next frame aligns");

    // 一帧拆 10+8 两段、相隔 2 ms：DMA 半满只产生一次 ReadFrame。
    FakeDbusQueue split;
    const auto split_frame = MarkerFrame(0xA2);
    split.FeedAt(10, std::vector<std::uint8_t>(split_frame.begin(), split_frame.begin() + 10));
    split.FeedAt(12, std::vector<std::uint8_t>(split_frame.begin() + 10, split_frame.end()));
    split.Run(40);
    Check(split.Clears() == 0 && split.Frames().size() == 1 &&
              split.Frames()[0] == split_frame,
          "split frame reads as one aligned frame");

    // 只有 12 字节就空闲：清空。
    FakeDbusQueue partial;
    partial.FeedAt(10, std::vector<std::uint8_t>{9, 8, 7, 6, 5, 4, 3, 2, 1, 0, 9, 8});
    partial.Run(40);
    Check(partial.Clears() == 1 && partial.Frames().empty(), "short idle frame clears");

    // 积攒两帧 36 字节才空闲：清空，之后的帧正常。
    FakeDbusQueue two;
    const auto tail = MarkerFrame(0xA3);
    two.FeedAt(10, std::vector<std::uint8_t>(36, 0xEE));
    two.FeedAt(40, std::vector<std::uint8_t>(tail.begin(), tail.end()));
    two.Run(70);
    Check(two.Clears() == 1 && two.Frames().size() == 1 && two.Frames()[0] == tail,
          "two queued frames clear then realign");

    // 轮询中断 25 ms，期间到一整帧：不读，清空；下一帧正常。
    FakeDbusQueue stall;
    const auto stall_frame = MarkerFrame(0xA4);
    stall.FeedAt(15, std::vector<std::uint8_t>(stall_frame.begin(), stall_frame.end()));
    stall.FeedAt(50, std::vector<std::uint8_t>(stall_frame.begin(), stall_frame.end()));
    stall.Run(9);
    stall.SkipTo(35);
    stall.Run(90);
    Check(stall.Clears() == 1 && stall.Frames().size() == 1 &&
              stall.Frames()[0] == stall_frame,
          "stall poll clears queued frame then realigns");

    // 每 7 ms 一帧（空闲约 5 ms）连续 1 s：除开头一次清空外全部读到且对齐。
    FakeDbusQueue stream;
    for (std::uint32_t ms = 0; ms < 1000; ms += 7) {
        const auto frame = MarkerFrame(static_cast<std::uint8_t>(ms & 0xFF));
        stream.FeedAt(ms, std::vector<std::uint8_t>(frame.begin(), frame.end()));
    }
    stream.Run(1100);
    Check(stream.Frames().size() >= 140 && stream.Clears() <= 1, "continuous stream stays aligned");

    // 毫秒计数回绕附近行为不变。
    FakeDbusQueue wrap;
    DbusFramer wrap_framer;
    const std::uint32_t near_wrap = 0xFFFFFF00u;
    Check(wrap_framer.Poll(near_wrap, 0) == DbusAction::None, "wrap first poll none");
    Check(wrap_framer.Poll(near_wrap + 2, 0) == DbusAction::None, "wrap quiet still none");
    Check(wrap_framer.Poll(near_wrap + 5, 0) == DbusAction::None, "wrap idle zero keeps aligned");
    Check(wrap_framer.Poll(near_wrap + 10, kDbusFrameSize) == DbusAction::None,
          "wrap frame arriving none");
    Check(wrap_framer.Poll(near_wrap + 12, kDbusFrameSize) == DbusAction::None,
          "wrap quiet frame none");
    Check(wrap_framer.Poll(near_wrap + 20, kDbusFrameSize) == DbusAction::ReadFrame,
          "wrap aligned frame reads across counter wrap");
}

void TestWheelAndManualCancel() {
    RefereeInput referee;
    for (Switch group : {Switch::Up, Switch::Middle, Switch::Down}) {
        for (int direction : {-1, 1}) {
            ModeLogic logic(false);
            RemoteInput input;
            input.online = true;
            input.right = Switch::Middle;
            input.left = group;
            input.wheel = direction;
            int aim_homes = 0, slider_homes = 0, cocks = 0, fetches = 0;
            for (int i = 0; i < 350; ++i) {
                const auto command = logic.Update(input, referee, 0.01);
                if (i < 199) {
                    Check(!command.home_aim && !command.home_slider && !command.cock_request &&
                              !command.fetch_request,
                          "wheel requires full two second hold");
                }
                aim_homes += command.home_aim;
                slider_homes += command.home_slider;
                cocks += command.cock_request;
                fetches += command.fetch_request;
            }
            Check(aim_homes == (direction > 0 && group == Switch::Up ? 1 : 0),
                  "wheel positive homes aim once only in the aim group");
            Check(slider_homes == (direction > 0 && group != Switch::Down ? 1 : 0),
                  "wheel positive homes slider once in the aim and slider groups");
            Check(fetches == (direction > 0 && group == Switch::Down ? 1 : 0),
                  "wheel positive in the loading group starts the fetch test once");
            Check(cocks == (direction < 0 && group == Switch::Middle ? 1 : 0),
                  "wheel negative cocks only slider exactly once");
            input.wheel = 0;
            logic.Update(input, referee, 0.01);
            input.wheel = direction;
            const auto retrigger = logic.Update(input, referee, 2.01);
            Check(retrigger.home_aim == (direction > 0 && group == Switch::Up) &&
                  retrigger.home_slider == (direction > 0 && group != Switch::Down) &&
                  retrigger.fetch_request == (direction > 0 && group == Switch::Down) &&
                  retrigger.cock_request == (direction < 0 && group == Switch::Middle),
                  "wheel neutral rearms trigger");
        }
    }
    ModeLogic logic(false);
    RemoteInput input;
    input.online = true;
    input.right = Switch::Middle;
    input.left = Switch::Middle;
    input.wheel = 1;
    Check(!logic.Update(input, referee, 1.5).home_slider, "wheel initial hold incomplete");
    input.wheel = -1;
    Check(!logic.Update(input, referee, 1.5).cock_request, "wheel direction resets timer");
    Check(logic.Update(input, referee, 0.51).cock_request, "wheel new direction reaches two seconds");
    input.wheel = 1;
    Check(!logic.Update(input, referee, 1.5).home_slider, "wheel opposite direction resets again");
    const auto rearmed = logic.Update(input, referee, 0.51);
    Check(!rearmed.home_aim && rearmed.home_slider, "wheel opposite direction rearms slider only");
    input.wheel = 0;
    input.left_x = 0.1;
    input.right_y = -0.1;
    Check(!logic.Update(input, referee, 0.01).stop_sequence, "manual ten percent boundary permitted");
    input.left_x = 0.101;
    Check(logic.Update(input, referee, 0.01).stop_sequence, "manual horizontal motion cancels");
    input.left_x = 0;
    input.right_y = -0.101;
    Check(logic.Update(input, referee, 0.01).stop_sequence, "manual vertical motion cancels");
    input.right_y = 0;
    input.left = Switch::Down;
    Check(logic.Update(input, referee, 0.01).stop_sequence, "manual group change cancels");
    Check(!logic.Update(input, referee, 0.01).stop_sequence, "manual unchanged group does not cancel");
    input.right = Switch::Down;
    input.wheel = -1;
    const auto powerless = logic.Update(input, referee, 3);
    Check(!powerless.home_aim && !powerless.home_slider && !powerless.cock_request, "powerless ignores wheel");
}

void TestMagnetToggle() {
    RefereeInput referee;
    for (Switch group : {Switch::Up, Switch::Middle, Switch::Down}) {
        for (int direction : {-1, 1}) {
            ModeLogic logic(false);
            RemoteInput input;
            input.online = true;
            input.right = Switch::Middle;
            input.left = group;
            input.wheel = direction;
            int toggles = 0, cocks = 0;
            for (int i = 0; i < 350; ++i) {
                const auto command = logic.Update(input, referee, 0.01);
                if (i < 199) {
                    Check(!command.magnet_toggle, "magnet toggle requires the full two second hold");
                }
                toggles += command.magnet_toggle;
                cocks += command.cock_request;
            }
            const bool loading_down = direction < 0 && group == Switch::Down;
            const bool slider_down = direction < 0 && group == Switch::Middle;
            Check(toggles == (loading_down ? 1 : 0),
                  "wheel down toggles the magnet once per hold only in the loading group");
            Check(cocks == (slider_down ? 1 : 0),
                  "slider group keeps the cock request and the loading group never cocks");
            input.wheel = 0;
            logic.Update(input, referee, 0.01);
            input.wheel = direction;
            const auto again = logic.Update(input, referee, kHomeWheelTime + 0.01);
            Check(again.magnet_toggle == loading_down && again.cock_request == slider_down,
                  "wheel neutral rearms the magnet toggle like the other wheel requests");
        }
    }
    ModeLogic logic(false);
    RemoteInput input;
    input.online = true;
    input.right = Switch::Middle;
    input.left = Switch::Middle;
    input.wheel = -1;
    Check(!logic.Update(input, referee, 1.5).magnet_toggle, "slider group wheel down does not toggle the magnet");
    input.left = Switch::Down;
    Check(!logic.Update(input, referee, 1.5).magnet_toggle, "group change restarts the magnet toggle hold");
    Check(logic.Update(input, referee, 0.51).magnet_toggle, "loading group toggles after its own two second hold");
    Check(!logic.Update(input, referee, 5).magnet_toggle, "a longer hold does not toggle the magnet again");
    input.right = Switch::Down;
    input.wheel = 0;
    logic.Update(input, referee, 0.01);
    input.wheel = -1;
    Check(!logic.Update(input, referee, 3).magnet_toggle, "powerless ignores the magnet toggle");

    ModeLogic guarded(true);
    RemoteInput remote;
    remote.online = true;
    remote.right = Switch::Middle;
    remote.left = Switch::Down;
    remote.wheel = -1;
    Check(!guarded.Update(remote, referee, 1.5).magnet_toggle, "partial hold does not toggle");
    remote.online = false;
    Check(!guarded.Update(remote, referee, 3).magnet_toggle, "offline remote cannot toggle");
    remote.online = true;
    Check(!guarded.Update(remote, referee, 1.5).magnet_toggle, "reconnection restarts the hold");
    Check(guarded.Update(remote, referee, 0.51).magnet_toggle, "reconnected valid hold toggles once");
    remote.left_x = kNan;
    Check(!guarded.Update(remote, referee, 3).magnet_toggle, "invalid remote cannot toggle");
    remote.left_x = 0;
    Check(!guarded.Update(remote, referee, 1.5).magnet_toggle, "invalid input restarts the hold");
    Check(guarded.Update(remote, referee, 0.51).magnet_toggle, "valid input rearms after invalid input");
    remote.right = Switch::Up;
    Check(!guarded.Update(remote, referee, 3).magnet_toggle, "automatic mode cannot toggle manually");
}

void TestMagnetGuard() {
    MagnetGuard guard;
    Check(!guard.On() && guard.Update(0.001, true) == MagnetCut::None, "the magnet guard starts de-energized");
    guard.Command(true);
    Check(guard.On() && guard.Update(kMagnetOnLimit - 0.01, true) == MagnetCut::None && guard.On(),
          "an on command energizes the magnet inside the on limit");
    guard.Command(true);
    Check(guard.Update(0.02, true) == MagnetCut::Expired && !guard.On(),
          "a repeated on command does not extend the on limit");
    Check(guard.Update(10, true) == MagnetCut::None && !guard.On(), "after the limit the magnet stays de-energized");
    guard.Command(true);
    Check(guard.On() && guard.Update(0.001, true) == MagnetCut::None,
          "a new on command after the limit starts a new pulse");
    guard.Command(false);
    Check(!guard.On() && guard.Update(0.001, true) == MagnetCut::None, "an off command de-energizes at once");
    guard.Command(true);
    guard.Update(kMagnetOnLimit - 0.01, true);
    guard.Command(false);
    guard.Command(true);
    Check(guard.Update(0.02, true) == MagnetCut::None && guard.On(),
          "an off command in between restarts the pulse timing");
    Check(guard.Update(0.001, false) == MagnetCut::Blocked && !guard.On(),
          "powerless or a fault de-energizes at once");
    guard.Command(true);
    Check(guard.Update(kNan, true) == MagnetCut::Blocked && !guard.On(), "an invalid time step de-energizes");
    guard.Command(true);
    Check(guard.Update(-0.001, true) == MagnetCut::Blocked && !guard.On(), "a negative time step de-energizes");
    Check(guard.Update(0.001, false) == MagnetCut::None, "a de-energized magnet reports no cut");
}

void TestStallGuard() {
    StallGuard low(100, 2, 1.0);
    for (int request : {100, -100, 0, 99, -99}) {
        Check(low.Update(request, 0, 10) == request && !low.Tripped(),
              "current at or below the limit never trips the stall guard");
    }

    StallGuard positive(100, 2, 1.0);
    for (int i = 0; i < 3; ++i) {
        Check(positive.Update(175, 2, 0.25) == 175 && !positive.Tripped(),
              "positive stall remains unrestricted before the timeout");
    }
    Check(positive.Update(175, 2, 0.25) == 100 && positive.Tripped(),
          "positive stall trips and clamps on the timeout tick");
    Check(positive.Update(175, 20, 0.25) == 100 && positive.Tripped(),
          "stall protection stays latched when the motor starts turning");
    Check(positive.Update(-175, 0, 0.25) == -100 && positive.Tripped(),
          "stall protection clamps a reversed request while latched");
    Check(positive.Update(100, 0, 0.25) == 100 && positive.Tripped(),
          "a request at the limit keeps stall protection active");
    for (int i = 0; i < 3; ++i) {
        Check(positive.Update(99, 0, 0.25) == 99 && positive.Tripped(),
              "stall protection waits for a sustained low request");
    }
    Check(positive.Update(100, 0, 0.25) == 100 && positive.Tripped(),
          "a request at the limit restarts the release timer");
    for (int i = 0; i < 4; ++i) { positive.Update(99, 0, 0.25); }
    Check(positive.Update(99, 0, 0.25) == 99 && !positive.Tripped(),
          "a sustained request below the limit releases stall protection");

    StallGuard negative(100, 2, 1.0);
    for (int i = 0; i < 3; ++i) {
        Check(negative.Update(-175, -2, 0.25) == -175 && !negative.Tripped(),
              "negative stall remains unrestricted before the timeout");
    }
    Check(negative.Update(-175, -2, 0.25) == -100 && negative.Tripped(),
          "negative stall trips and clamps on the timeout tick");
    Check(negative.Update(std::numeric_limits<int>::min(), 0, 0.25) == -100,
          "stall clamp handles the most negative integer request");
    Check(negative.Update(-100, 0, 0.25) == -100 && negative.Tripped(),
          "a negative request at the limit keeps stall protection active");
    for (int i = 0; i < 4; ++i) { negative.Update(-99, 0, 0.25); }
    Check(negative.Update(-99, 0, 0.25) == -99 && !negative.Tripped(),
          "a request inside the limit releases stall protection");

    StallGuard reset(100, 2, 1.0);
    for (int i = 0; i < 3; ++i) { reset.Update(175, 0, 0.25); }
    Check(reset.Update(175, 2.01, 0.25) == 175 && !reset.Tripped(),
          "speed above the threshold resets stall timing");
    for (int i = 0; i < 3; ++i) { reset.Update(175, 0, 0.25); }
    Check(!reset.Tripped() && reset.Update(99, 0, 0.25) == 99,
          "a low current request resets stall timing");
    for (int i = 0; i < 3; ++i) { reset.Update(175, 0, 0.25); }
    Check(!reset.Tripped() && reset.Update(175, 0, 0.25) == 100 && reset.Tripped(),
          "stall timing restarts after a reset");

    StallGuard gap(100, 2, 1.0);
    Check(gap.Update(175, 0, 1.0) == 100 && gap.Tripped(),
          "stall protection trips before a long feedback gap");
    Check(gap.Update(0, 0, 1.0) == 0 && gap.Tripped(),
          "one low request after a feedback gap does not prove a sustained low request");
    Check(gap.Update(0, 0, 1.0) == 0 && !gap.Tripped(),
          "stall protection releases after a full observed low-request interval");

    const double inf = std::numeric_limits<double>::infinity();
    for (double invalid_dt : {kNan, inf, -0.25}) {
        StallGuard invalid(100, 2, 1.0);
        Check(invalid.Update(175, 0, invalid_dt) == 100 && invalid.Tripped(),
              "an invalid time step trips and clamps immediately");
        for (int i = 0; i < 4; ++i) { invalid.Update(0, 0, 0.25); }
        Check(invalid.Update(0, 0, 0.25) == 0 && !invalid.Tripped(),
              "a valid low request releases protection after invalid input");
    }
    for (double invalid_rpm : {kNan, inf, -inf}) {
        StallGuard invalid(100, 2, 1.0);
        Check(invalid.Update(-175, invalid_rpm, 0.25) == -100 && invalid.Tripped(),
              "an invalid speed trips and clamps immediately");
    }
    StallGuard invalid_low(100, 2, 1.0);
    Check(invalid_low.Update(25, kNan, 0.25) == 25 && invalid_low.Tripped(),
          "invalid feedback trips without increasing a small request");

    StallGuard derated(150, 2, 1.0);
    for (int i = 0; i < 4; ++i) { derated.Update(175, 0, 0.25); }
    Check(derated.Tripped() && derated.Update(175, 0, 0.25) == 150, "a raised limit clamps at its own value");
    derated.SetLimit(100);
    Check(derated.Limit() == 100 && derated.Update(175, 0, 0.25) == 100,
          "lowering the limit while tripped clamps to the new limit at once");
    for (int i = 0; i < 5; ++i) { derated.Update(120, 0, 0.25); }
    Check(derated.Tripped(), "release compares the request with the current limit");
    StallGuard restarted(kArmBoostCurrent, kArmStallRpm, kArmStallTime);
    restarted.Update(kArmCurrentCap, 0, 2.1);
    const bool tripped = restarted.Tripped();
    restarted.Reset();
    Check(tripped && !restarted.Tripped() && restarted.Update(kArmCurrentCap, 0, 0.001) == kArmCurrentCap,
          "reset re-arms the stall guard");
}

void TestFaultReset() {
    RefereeInput referee;
    RemoteInput input;
    input.online = true;
    ModeLogic logic(false);
    Check(!logic.Update(input, referee, kFaultResetTime + 0.01).fault_reset,
          "powerless hold does not reset until manual transition");
    input.right = Switch::Middle;
    Check(logic.Update(input, referee, 0.01).fault_reset, "powerless to manual resets fault");
    Check(!logic.Update(input, referee, 0.01).fault_reset, "fault reset is a single tick");
    input.right = Switch::Down;
    logic.Update(input, referee, kFaultResetTime - 0.01);
    input.right = Switch::Middle;
    Check(!logic.Update(input, referee, 0.01).fault_reset, "short powerless hold cannot reset");

    for (int interruption = 0; interruption < 4; ++interruption) {
        ModeLogic interrupted(false);
        input = RemoteInput{};
        input.online = true;
        interrupted.Update(input, referee, kFaultResetTime);
        if (interruption == 0) { input.online = false; }
        if (interruption == 1) { input.left_x = kNan; }
        if (interruption == 2) { input.right = Switch::Up; }
        if (interruption == 3) { input.right = static_cast<Switch>(9); }
        Check(!interrupted.Update(input, referee, 0.01).fault_reset,
              "offline invalid or other switch interrupts reset timer");
        input = RemoteInput{};
        input.online = true;
        interrupted.Update(input, referee, kFaultResetTime - 0.01);
        input.right = Switch::Middle;
        Check(!interrupted.Update(input, referee, 0.01).fault_reset,
              "interrupted powerless hold must start over");
        input.right = Switch::Down;
        interrupted.Update(input, referee, kFaultResetTime);
        input.right = Switch::Middle;
        Check(interrupted.Update(input, referee, 0.01).fault_reset,
              "full valid hold rearms fault reset");
    }

    Safety safety;
    for (int i = 0; i < 5; ++i) { Check(safety.MotorFeedback(i, 2), "fresh motor feedback"); }
    Check(safety.RemoteFeedback(2) && safety.RefereeFeedback(2), "fresh input feedback");
    safety.Latch(SafetyFault::LatchFailed);
    Check(safety.Check(2.01, true) == SafetyFault::LatchFailed, "mechanism fault stays latched");
    safety.ClearLatched();
    Check(safety.Check(2.02, true) == SafetyFault::None, "clear latch preserves fresh feedback");
    Check(safety.Check(2.2, false) == SafetyFault::RemoteOffline,
          "clear latch does not extend online lifetime");
    Check(safety.RemoteFeedback(2.2) && safety.Check(2.2, false) == SafetyFault::MotorOffline,
          "clear latch preserves motor timeout");

    FakeIo io;
    io.state.all_homed = false;
    io.state.latch_state = LatchState::Unknown;
    io.state.slider = kCockPosition;
    DartInventory inventory;
    LaunchSequence sequence(io, inventory);
    sequence.CommandCock();
    sequence.Tick(0);
    Check(sequence.Fault() == SafetyFault::NotHomed && io.hold_requested,
          "faulted sequence holds supported slider");
    sequence.Reset();
    Check(sequence.Fault() == SafetyFault::None && !sequence.Busy() && io.hold_requested &&
          io.state.latch_state == LatchState::Unknown && Safety::SliderMustHold(io.state),
          "sequence reset keeps supported slider holding and latch unknown");
}

void TestStickDeadband() {
    RefereeInput referee;
    for (Switch group : {Switch::Up, Switch::Middle, Switch::Down}) {
        ModeLogic logic(false);
        RemoteInput input;
        input.online = true;
        input.right = Switch::Middle;
        input.left = group;
        for (double value : {0.04, 0.05, -0.04, -0.05, 0.12, -0.14, 1.0, -1.0, 0.5, -0.5}) {
            input.left_x = input.right_y = value;
            const auto command = logic.Update(input, referee, 0.01);
            const double scaled = std::fabs(value) <= 0.05 ? 0 :
                std::copysign((std::fabs(value) - 0.05) / 0.95, value);
            if (group == Switch::Up) {
                Check(Near(command.yaw_rate, scaled * kManualYawSpeed) &&
                      Near(command.pitch_rate, scaled * kManualPitchSpeed), "aim stick deadband");
            } else if (group == Switch::Middle) {
                Check(Near(command.lock_rate, scaled * kServoSpeed) &&
                      Near(command.slider_rate, scaled * kManualSliderSpeed), "slider stick deadband");
            } else {
                const double arm = std::fabs(value) <= kArmStickDeadband ? 0 :
                    std::copysign(std::pow((std::fabs(value) - kArmStickDeadband) / (1 - kArmStickDeadband),
                                           kArmStickExponent), value);
                Check(Near(command.arm_rate, arm * kArmSpeed) &&
                      Near(command.crank_rate, scaled * kServoSpeed), "loading stick deadband with the arm curve");
            }
        }
        input.left_x = kNan;
        const auto invalid = logic.Update(input, referee, 0.01);
        Check(invalid.mode == Mode::Powerless && invalid.stop_sequence &&
              invalid.yaw_rate == 0 && invalid.lock_rate == 0 && invalid.arm_rate == 0,
              "invalid stick stays powerless");
    }
}

// 和 LauncherHardware::ArmConfig 一致的摆臂轴配置（适配层不参与主机编译）。
AxisConfig ArmAxisConfig() {
    AxisConfig config{kEncoderRange / (2 * kPi), kArmMin, kArmMax, kArmMin, Radians(1), Radians(1),
                      Radians(0.1), -1, kArmCurrentCap, 16384, kArmPos, kArmSpeedGains};
    config.hold_on_release = true;
    config.jog_moves_target = true;
    config.jog_lead = kArmJogLead;
    config.hold_deadband = kArmHoldDeadband;
    config.hold_integral_limit = kArmBoostCurrent;
    config.approach_gain = kArmApproachGain;
    config.overspeed_rpm = kArmOverspeedRpm;
    config.overspeed_bleed_time = kArmOverspeedBleedTime;
    config.overspeed_filter_time = kArmOverspeedFilterTime;
    config.gravity_current = kArmGravityCurrent;
    config.gravity_zero = kArmGravityZero;
    config.gravity_fade = kArmGravityFade;
    config.jog_friction_current = kArmJogFrictionCurrent;
    config.jog_friction_fade = kArmJogFrictionFade;
    config.release_still_rpm = kArmStallRpm;
    config.move_creep = kArmMoveCreep;
    config.move_tolerance = kArmMoveTolerance;
    config.move_near = kArmMoveNear;
    config.move_settle_time = kArmMoveSettleTime;
    config.move_still_band = kArmMoveStillBand;
    config.move_push = kArmMovePush;
    config.move_push_time = kArmMovePushTime;
    return config;
}

void TestArmTargetJog() {
    for (int direction : {-1, 1}) {
        const double limit = direction > 0 ? kArmMax : kArmMin;
        MotorAxis stuck(ArmAxisConfig());
        stuck.Feedback(0, 0);
        Check(stuck.HomeAt(0) && stuck.Jog(direction * kArmSpeed), "arm target jog starts from a homed arm");
        stuck.Update(0.001, true, true);
        Check(direction * stuck.Target() > 0 && direction * stuck.Target() <= kArmJogLead,
              "arm jog moves the target in the stick direction");
        int pushing = 0;
        for (int i = 0; i < 2000; ++i) { pushing = stuck.Update(0.001, true, true); }
        Check(Near(stuck.Target(), direction * kArmJogLead),
              "a stuck arm target stops at the jog lead instead of running away");
        Check(direction * pushing > kArmBoostCurrent, "a stuck arm builds more than the hold limit while pushed");
        Check(stuck.Jog(0) && Near(stuck.Target(), 0), "release holds where the arm actually is");
        const int held = stuck.Update(0.001, true, true);
        Check(std::abs(direction * held - kArmBoostCurrent) <= 1,
              "release keeps the pushing current but caps it at the cool-motor limit");
        Check(stuck.Jog(0) && stuck.Update(0.001, true, true) == held,
              "repeated zero jogs neither recapture the target nor clear the support");
        Check(stuck.Settled(kServoTolerance, Radians(1)), "a released arm counts as settled at its hold target");
        Check(stuck.Update(0.001, false, true) == 0, "disabled arm sends no current");
        stuck.Feedback(stuck.PositionToCounts(direction * Radians(10)), 0);
        Check(stuck.Update(0.001, true, true) == 0,
              "a re-enabled arm waits for a new command instead of pulling back to the old target");
        const int gravity_only = static_cast<int>(kArmGravityCurrent * std::sin(direction * Radians(10)));
        Check(stuck.Jog(0) && Near(stuck.Target(), direction * Radians(10)) &&
                  std::abs(stuck.Update(0.001, true, true) - gravity_only) <= 1,
              "the first zero jog after a disable holds the new position with gravity feedforward only");

        MotorAxis edge(ArmAxisConfig());
        const double start = limit - direction * Radians(10);
        edge.Feedback(edge.PositionToCounts(start), 0);
        Check(edge.HomeAt(start) && edge.Jog(direction * kArmSpeed), "arm jog approaches its soft limit");
        double previous = edge.Target();
        bool slowed = true, beyond = false;
        for (int i = 0; i < 3000; ++i) {
            edge.Feedback(edge.PositionToCounts(edge.Target()), 0);
            edge.Update(0.001, true, true);
            const double speed = direction * (edge.Target() - previous) / 0.001;
            if (speed > direction * (limit - previous) * kArmApproachGain + 1e-9) { slowed = false; }
            if (direction * (edge.Target() - limit) > 0) { beyond = true; }
            previous = edge.Target();
        }
        Check(slowed && !beyond && direction * (limit - edge.Target()) < Radians(0.1),
              "the arm target slows down near the soft limit and stops on it");
        for (int i = 0; i < 1000; ++i) {
            edge.Feedback(edge.PositionToCounts(limit - direction * Radians(1)), 0);
            edge.Update(0.001, true, true);
        }
        edge.Feedback(edge.PositionToCounts(limit), 0);
        int at_limit = 0;
        for (int i = 0; i < 100; ++i) { at_limit = edge.Update(0.001, true, true); }
        Check(direction * at_limit > 0, "holding the stick at the soft limit keeps the outward support current");
        Check(edge.Jog(0) && Near(edge.Target(), limit) && std::abs(edge.Update(0.001, true, true) - at_limit) <= 1,
              "releasing at the soft limit holds there without dropping the support");
        edge.Feedback(edge.PositionToCounts(limit + direction * Radians(1)), 0);
        int outside = 0;
        for (int i = 0; i < 500; ++i) { outside = edge.Update(0.001, true, true); }
        Check(direction * outside < direction * at_limit,
              "an arm pushed beyond the soft limit gets less outward current");

        MotorAxis lurch(ArmAxisConfig());
        lurch.Feedback(0, 0);
        lurch.HomeAt(0);
        lurch.Jog(direction * kArmSpeed);
        for (int i = 0; i < 2000; ++i) { lurch.Update(0.001, true, true); }
        lurch.Jog(0);
        lurch.Update(0.001, true, true);
        lurch.Feedback(0, -direction * 20);
        int falling = 0;
        for (int i = 0; i < 50; ++i) { falling = lurch.Update(0.001, true, true); }
        Check(direction * falling > kArmBoostCurrent, "the support integral stays when the arm falls against it");
        lurch.Feedback(0, 0);
        int resting = 0;
        for (int i = 0; i < 5; ++i) { resting = lurch.Update(0.001, true, true); }
        lurch.Feedback(0, direction * 20);
        int spiked = 0;
        for (int i = 0; i < 5; ++i) { spiked = lurch.Update(0.001, true, true); }
        lurch.Feedback(0, 0);
        int after_spike = 0;
        for (int i = 0; i < 5; ++i) { after_spike = lurch.Update(0.001, true, true); }
        Check(direction * spiked < direction * resting && direction * after_spike > direction * resting - 200,
              "a speed spike at the hold target does not bleed away the support (2026-11-12 car log)");
        lurch.Feedback(lurch.PositionToCounts(direction * Radians(1)), direction * 20);
        int surging = 0;
        for (int i = 0; i < 50; ++i) { surging = lurch.Update(0.001, true, true); }
        Check(direction * surging < 0, "stored support bleeds away when the arm surges past its target");
    }
    AxisConfig mirrored_config = ArmAxisConfig();
    mirrored_config.counts_per_unit = -mirrored_config.counts_per_unit;
    MotorAxis mirrored(mirrored_config);
    mirrored.Feedback(0, 0);
    Check(mirrored.HomeAt(kArmMax - Radians(1)) && mirrored.Jog(kArmSpeed), "a mirrored arm starts a jog");
    int mirrored_command = 0;
    for (int i = 0; i < 500; ++i) { mirrored_command = mirrored.Update(0.001, true, true); }
    Check(mirrored.Target() <= kArmMax && mirrored.Target() > kArmMax - Radians(1) && mirrored_command < 0,
          "a mirrored axis moves its target the same way and drives with the mirrored current sign");

    for (int direction : {-1, 1}) {
        const double seat = direction * Radians(40);
        const double gravity = kArmGravityCurrent * std::sin(seat);
        MotorAxis fed(ArmAxisConfig());
        fed.Feedback(fed.PositionToCounts(seat), 0);
        Check(fed.HomeAt(seat) && fed.Jog(0) && std::abs(fed.Update(0.001, true, true) - gravity) <= 1,
              "a freshly held arm gets exactly the gravity feedforward for its angle");
        AxisConfig flipped_config = ArmAxisConfig();
        flipped_config.counts_per_unit = -flipped_config.counts_per_unit;
        MotorAxis flipped(flipped_config);
        flipped.Feedback(0, 0);
        Check(flipped.HomeAt(seat) && flipped.Jog(0) && std::abs(flipped.Update(0.001, true, true) + gravity) <= 1,
              "a mirrored axis drives the gravity feedforward with the mirrored current sign");
        const double limit = direction > 0 ? kArmMax : kArmMin;
        MotorAxis faded(ArmAxisConfig());
        faded.Feedback(0, 0);
        faded.HomeAt(limit + direction * kArmGravityFade);
        Check(faded.Jog(0) && faded.Update(0.001, true, true) == 0,
              "gravity feedforward fades out beyond the soft limit");
        MotorAxis started(ArmAxisConfig());
        started.Feedback(0, 0);
        Check(started.HomeAt(0) && started.Jog(direction * kArmSpeed) &&
                  direction * started.Update(0.001, true, true) >= kArmJogFrictionCurrent,
              "a jog adds friction feedforward in its direction from the first tick");

        // 2026-11-12 21:05~21:29 实车：从镖座往回拉时摆臂还没动，超速泄放就把托住重力的积分泄光，摆臂突然掉向中间。
        MotorAxis pulled(ArmAxisConfig());
        pulled.Feedback(pulled.PositionToCounts(seat), 0);
        pulled.HomeAt(seat);
        pulled.Jog(direction * kArmSpeed);
        for (int i = 0; i < 2000; ++i) { pulled.Update(0.001, true, true); }
        pulled.Jog(0);
        const int supported = pulled.Update(0.001, true, true);
        pulled.Jog(-direction * 0.2);
        int pulling = 0;
        for (int i = 0; i < 50; ++i) { pulling = pulled.Update(0.001, true, true); }
        Check(std::abs(direction * supported - kArmBoostCurrent) <= 1 &&
                  direction * pulling > direction * supported - kArmJogFrictionCurrent - 1300,
              "pulling a stuck arm back from its seat keeps most of the support current (2026-11-12 car log)");
    }
}

void TestArmStallTracking() {
    for (int direction : {-1, 1}) {
        MotorAxis axis(ArmAxisConfig());
        StallGuard guard(kArmStallCurrent, kArmStallRpm, kArmStallTime);
        axis.Feedback(0, 0);
        Check(axis.HomeAt(direction * Radians(35)) && axis.Jog(direction * 0.2),
              "stalled arm begins a bidirectional jog");
        int request = 0;
        for (int i = 0; i < 20000; ++i) {
            request = axis.Update(0.001, true, true);
            const int actual = guard.Update(request, 0, 0.001);
            if (actual != request) { axis.TrackLimitedCurrent(request, actual); }
        }
        Check(guard.Tripped() && direction * request <= kArmStallCurrent + 300,
              "stall-limited arm speed integral tracks the actual current");
        bool stayed_limited = true;
        for (int pattern : {0, 1}) {
            for (int i = 0; i < 10000; ++i) {
                const int sampled = pattern == 0 ? (i / 100) % 2 : (i / 100) % 5 - 2;
                const double rpm = direction * sampled;
                axis.Feedback(0, rpm);
                request = axis.Update(0.001, true, true);
                const int actual = guard.Update(request, rpm, 0.001);
                if (actual != request) { axis.TrackLimitedCurrent(request, actual); }
                if (std::abs(actual) > kArmStallCurrent) { stayed_limited = false; }
            }
        }
        Check(stayed_limited, "speed quantization cannot repeatedly release stall protection");
        Check(axis.Update(0.001, false, true) == 0 && axis.Update(0.001, true, false) == 0,
              "stall tracking cannot cause output when disabled or offline");
    }
}

// 摆臂受力模型：往中间拉的重力、库仑摩擦、1 ms 下发延迟、编码器和 rpm 截断量化、堵转保护和限流回灌。
// 惯量、重力和摩擦是按 11-11~11-12 日志估的假设，不是实车预测；只用来卡住松手下滑、限位回摆和越限。
struct ArmPlant {
    double inertia, gravity, stiction, friction;
    double angle = 0, speed = 0, obstacle = 0;
    int obstacle_side = 0;
    // 镖座往回顶的弹性：越过 spring_start 以后按压进去的角度 × spring（N·m/rad）推回中间；spring_side 为 0 表示没有。
    double spring = 0, spring_start = 0;
    int spring_side = 0;
    bool stuck = true, hit = false;
    void Step(double torque, double dt) {
        const double pressed = spring_side != 0 ? std::fmax(spring_side * (angle - spring_start), 0.0) : 0;
        const double drive = torque - gravity * std::sin(angle) - spring_side * spring * pressed;
        if (stuck && std::fabs(drive) <= stiction) {
            speed = 0;
            return;
        }
        stuck = false;
        const double direction = speed != 0 ? (speed > 0 ? 1.0 : -1.0) : (drive > 0 ? 1.0 : -1.0);
        double next = speed + (drive - friction * direction - 0.01 * speed) / inertia * dt;
        if (next * direction < 0) {
            next = 0;
            stuck = true;
        }
        speed = next;
        angle += speed * dt;
        // 硬挡按 11-11 手转快碰到的位置：左 -49.3°，右 +54.5°。
        if (angle <= Radians(-49.3)) { angle = Radians(-49.3); speed = std::fmax(speed, 0.0); hit = true; }
        if (angle >= Radians(54.5)) { angle = Radians(54.5); speed = std::fmin(speed, 0.0); hit = true; }
        if (obstacle_side > 0 && angle >= obstacle) { angle = obstacle; speed = std::fmin(speed, 0.0); }
        if (obstacle_side < 0 && angle <= obstacle) { angle = obstacle; speed = std::fmax(speed, 0.0); }
    }
};

struct ArmRig {
    ArmPlant plant;
    MotorAxis axis{ArmAxisConfig()};
    StallGuard guard{kArmStallCurrent, kArmStallRpm, kArmStallTime};
    long tick = 0;
    int applied = 0;
    bool stick = true;
    double rpm = 0;
    explicit ArmRig(const ArmPlant &model) : plant(model) {
        Sense();
        axis.HomeAt(axis.Position());
        axis.Stop();
    }
    void Sense() {
        rpm = std::trunc(plant.speed * 60 / (2 * kPi));
        axis.Feedback(static_cast<double>(std::llround(plant.angle * kEncoderRange / (2 * kPi))), rpm);
    }
    // 和适配层顺序一致：先算本拍电流，每 10 拍发一次点动，再过堵转保护；电流下一拍才生效。
    void Tick(double rate) {
        Sense();
        guard.SetLimit(ArmStallLimit(30));
        const int request = axis.Update(0.001, true, true);
        if (tick++ % 10 == 0 && stick) { axis.Jog(rate); }
        const int actual = guard.Update(request, rpm, 0.001);
        if (actual != request) { axis.TrackLimitedCurrent(request, actual); }
        const double torque = applied * 3.0 / 16384 * 0.741;
        for (int i = 0; i < 10; ++i) { plant.Step(torque, 0.0001); }
        applied = actual;
    }
    void Run(double seconds, double rate) {
        for (long i = 0, n = std::lround(seconds * 1000); i < n; ++i) { Tick(rate); }
    }
};

void TestArmMoveTo() {
    MotorAxis axis(ArmAxisConfig());
    axis.Feedback(0, 0);
    Check(!axis.MoveTo(Radians(10), kArmAutoSpeed), "an arm without a zero refuses MoveTo");
    axis.HomeAt(0);
    Check(axis.MoveTo(Radians(10), kArmAutoSpeed) && axis.Moving(), "MoveTo starts a move");
    Check(!axis.MoveTo(kNan, kArmAutoSpeed) && !axis.MoveTo(0, 0) && !axis.MoveTo(0, -1),
          "MoveTo rejects invalid goals and speeds");
    axis.Jog(0.1);
    const bool jog_ended = !axis.Moving();
    axis.MoveTo(Radians(10), kArmAutoSpeed);
    axis.Stop();
    const bool stop_ended = !axis.Moving();
    axis.MoveTo(Radians(10), kArmAutoSpeed);
    axis.Update(0.001, false, true);
    Check(jog_ended && stop_ended && !axis.Moving(), "a stick jog, a stop or losing power ends the move");
    Check(axis.MoveTo(kArmMoveTolerance * 0.5, kArmAutoSpeed) && !axis.Moving(),
          "a goal already reached just holds");
    MotorAxis slider(SliderConfig());
    FinishHome(slider);
    Check(!slider.MoveTo(0.1, 0.05), "axes without jog_moves_target refuse MoveTo");

    for (double inertia : {0.01, 0.03}) {
        for (const ArmPlant &model : {ArmPlant{inertia, 0.95, 0.45, 0.35},
                                      ArmPlant{inertia, 1.3, 0.45, 0.35},
                                      ArmPlant{inertia, 0.95, 0.33, 0.25}}) {
            ArmRig rig(model);
            rig.stick = false;
            rig.Run(0.3, 0);
            for (double goal : {kFetchLeft, kFetchRight, 0.0}) {
                const double direction = goal > rig.plant.angle ? 1 : -1;
                double overshoot = 0, beyond = 0, max_speed = 0;
                const auto sample = [&]() {
                    overshoot = std::fmax(overshoot, (rig.plant.angle - goal) * direction);
                    beyond = std::fmax(beyond, std::fmax(rig.plant.angle - kArmMax, kArmMin - rig.plant.angle));
                    max_speed = std::fmax(max_speed, std::fabs(rig.plant.speed));
                };
                rig.guard.Reset();
                const bool started = rig.axis.MoveTo(goal, kArmAutoSpeed);
                int ticks = 0;
                for (; ticks < std::lround(kFetchArmTimeout * 1000) && rig.axis.Moving(); ++ticks) {
                    rig.Tick(0);
                    sample();
                }
                for (int tick = 0; tick < 500; ++tick) {
                    rig.Tick(0);
                    sample();
                }
                const double error = std::fabs(rig.plant.angle - goal);
                const double parked = rig.plant.angle;
                double drift = 0;
                for (int tick = 0; tick < 3000; ++tick) {
                    rig.Tick(0);
                    sample();
                    drift = std::fmax(drift, std::fabs(rig.plant.angle - parked));
                }
                if (!started || rig.axis.Moving() || error > Radians(1) || overshoot > Radians(1) ||
                    beyond > Radians(0.5) || rig.plant.hit || max_speed > 2 * kArmAutoSpeed || drift > Radians(0.5)) {
                    std::fprintf(stderr, "MoveTo model I=%.2f gravity=%.2f stiction=%.2f friction=%.2f goal=%.2f "
                                         "time=%.3f error=%.4f overshoot=%.4f beyond=%.4f max_speed=%.3f drift=%.4f hit=%d moving=%d\n",
                                 inertia, model.gravity, model.stiction, model.friction, goal * 180 / kPi,
                                 ticks * 0.001, error * 180 / kPi, overshoot * 180 / kPi, beyond * 180 / kPi,
                                 max_speed * 180 / kPi, drift * 180 / kPi, rig.plant.hit, rig.axis.Moving());
                }
                Check(started && ticks < std::lround(kFetchArmTimeout * 1000) && !rig.axis.Moving(),
                      "an automatic arm move arrives before the fetch timeout");
                Check(error <= Radians(1), "an automatic arm move ends within a degree of its goal");
                Check(overshoot <= Radians(1) && beyond <= Radians(0.5) && !rig.plant.hit,
                      "an automatic arm move barely overshoots and never reaches a stop");
                Check(max_speed <= 2 * kArmAutoSpeed, "an automatic arm move is never faster than a full-stick swing");
                Check(drift <= Radians(0.5), "an arm parked by an automatic move stays put");
            }
        }
    }
    // 镖座比终点早 0.45° 挡住（在 kArmMoveTolerance 外、kArmMoveNear 内）：卡住一会儿就算走到，
    // 按挡住的位置保持，不一直顶到超时报故障。
    for (double inertia : {0.01, 0.03}) {
        for (int direction : {-1, 1}) {
            const double goal = direction > 0 ? kFetchRight : kFetchLeft;
            ArmRig rig(ArmPlant{inertia, 0.95, 0.45, 0.35});
            rig.stick = false;
            rig.plant.obstacle = goal - direction * Radians(0.45);
            rig.plant.obstacle_side = direction;
            rig.Run(0.3, 0);
            rig.guard.Reset();
            const bool started = rig.axis.MoveTo(goal, kArmAutoSpeed);
            int ticks = 0;
            for (; ticks < std::lround(kFetchArmTimeout * 1000) && rig.axis.Moving(); ++ticks) { rig.Tick(0); }
            Check(started && !rig.axis.Moving() && std::fabs(rig.plant.angle - rig.plant.obstacle) < Radians(0.1) &&
                      !rig.plant.hit,
                  "an automatic arm move blocked just short of its goal ends there instead of timing out");
        }
    }
    // 11-13 实车：左镖座从约 −40.3° 起有东西往回顶，磁铁对准要压到 −41.65°；23:43 追踪在 −42.5° 往外推要约 1.6 A，
    // 弹性约 5 N·m/rad。自动移动压进去时只有几°/s，不能半路当成卡住停下，也不能顶到超时。
    for (double inertia : {0.01, 0.03}) {
        for (double spring : {5.0, 10.0}) {
            ArmRig rig(ArmPlant{inertia, 0.95, 0.45, 0.35});
            rig.stick = false;
            rig.plant.spring = spring;
            rig.plant.spring_start = Radians(-40.3);
            rig.plant.spring_side = -1;
            rig.Run(0.3, 0);
            rig.guard.Reset();
            const bool started = rig.axis.MoveTo(kFetchLeft, kArmAutoSpeed);
            int ticks = 0;
            for (; ticks < std::lround(kFetchArmTimeout * 1000) && rig.axis.Moving(); ++ticks) { rig.Tick(0); }
            rig.Run(0.5, 0);
            const double parked = rig.plant.angle;
            double drift = 0;
            for (int tick = 0; tick < 3000; ++tick) {
                rig.Tick(0);
                drift = std::fmax(drift, std::fabs(rig.plant.angle - parked));
            }
            const bool pressed = started && !rig.axis.Moving() && std::fabs(parked - kFetchLeft) < Radians(0.5) &&
                drift < Radians(0.5) && !rig.plant.hit;
            if (!pressed) {
                std::fprintf(stderr, "left seat model I=%.2f spring=%.0f time=%.3f parked=%.3f drift=%.3f moving=%d",
                             inertia, spring, ticks * 0.001, parked * 180 / kPi, drift * 180 / kPi, rig.axis.Moving());
                std::fputc(10, stderr);
            }
            Check(pressed, "an automatic move presses the arm into the springy left seat and holds it there");
        }
    }
}

void TestLoadFromFetch() {
    {
        FakeIo io;
        io.state.latch_state = LatchState::Released;
        DartInventory inventory;
        inventory.ResetManual();
        LaunchSequence sequence(io, inventory);
        Check(sequence.CommandFetchTest(), "slow crank setup fetches a dart");
        RunSequence(sequence, io);
        Check(sequence.CommandLoadFromFetch(), "slow crank setup starts standalone loading");
        double now = 1000;
        for (int tick = 0; tick < 20000 && sequence.Busy(); ++tick) {
            io.Advance();
            sequence.Tick(now);
            now += 0.01;
            if (std::string(sequence.StepName()) == "装填：推杆下放") { break; }
        }
        Check(sequence.Busy() && !io.CrankAt(kCrankSeat), "slow crank starts its descent before arrival");
        io.blocked = true;
        for (int tick = 0; tick < 80; ++tick) {
            io.Advance();
            sequence.Tick(now);
            now += 0.01;
            Check(!io.magnet && std::string(sequence.StepName()) == "装填：推杆下放",
                  "relay stays off while the crank has not reached its commanded depth");
        }
        io.blocked = false;
        for (int tick = 0; tick < 20 && sequence.Busy(); ++tick) {
            io.Advance();
            sequence.Tick(now);
            now += 0.01;
            if (std::string(sequence.StepName()) == "装填：等待推杆压到位") { break; }
        }
        Check(io.CrankAt(kCrankSeat) && sequence.Busy() && !io.magnet,
              "extra settling starts after the slow crank reaches its depth");
        const double wait_started = now - 0.01;
        for (; now - wait_started < kLoadCrankSettleTime - 0.001; now += 0.01) {
            io.Advance();
            sequence.Tick(now);
            Check(!io.magnet && inventory.Held() && Near(io.crank_target, kCrankSeat),
                  "the full extra wait keeps the relay off and the crank lowered");
        }
        for (int tick = 0; tick < 20 && !io.magnet && sequence.Busy(); ++tick) {
            io.Advance();
            sequence.Tick(now);
            now += 0.01;
        }
        Check(io.magnet && inventory.Seated() && Near(io.crank_target, kCrankSeat),
              "relay energizes after settling while the crank remains at its depth");
        RunSequence(sequence, io, now);
        Check(sequence.Fault() == SafetyFault::None && !sequence.Busy() && sequence.Shots() == 0 &&
                  io.state.latch_state == LatchState::Latched && Near(io.state.slider, kSliderPark),
              "slow crank standalone loading finishes locked and parked without firing");
    }
    for (int side : {-1, 1}) {
        for (LatchState latch : {LatchState::Released, LatchState::Latched, LatchState::Unknown}) {
            FakeIo io;
            DartInventory inventory;
            inventory.ResetManual();
            LaunchSequence sequence(io, inventory);
            double now = 0;
            const auto run = [&]() {
                for (int tick = 0; tick < 20000 && sequence.Busy(); ++tick) {
                    io.Advance();
                    sequence.Tick(now);
                    now += 0.01;
                }
            };
            if (side > 0) {
                Check(sequence.CommandFetchTest(), "loading setup fetches the first left dart");
                run();
                sequence.ReleaseFetch();
            }
            Check(sequence.CommandFetchTest(), "standalone loading first fetches its selected dart");
            run();
            Check(sequence.FetchHolding() && Near(io.state.arm, side < 0 ? kFetchLeft : kFetchRight),
                  "standalone loading starts with the selected dart held above its holder");
            io.state.latch_state = latch;
            io.arm_log.clear();
            io.crank_log.clear();
            io.magnet_log.clear();
            Check(sequence.CommandLoadFromFetch() && inventory.Held() && !inventory.Seated() &&
                      inventory.Remaining() == 1 && inventory.HeldSide() == side &&
                      !inventory.Fault() && !sequence.FetchHolding(),
                  "accepted loading transfers the fetched dart into a single held inventory");
            bool saw_rise = false, saw_seat = false;
            double seat_arrived = -1;
            for (int tick = 0; tick < 20000 && sequence.Busy(); ++tick) {
                io.Advance();
                sequence.Tick(now);
                now += 0.01;
                const std::string label = sequence.StepName();
                if (label == "装填：慢慢抬升到磁铁正下方") {
                    saw_rise = saw_rise || Near(io.slider_target, kLoadPosition);
                }
                if (label == "装填：推杆下放") {
                    saw_seat = saw_seat || Near(io.crank_target, kCrankSeat);
                    if (seat_arrived < 0 && io.CrankAt(kCrankSeat)) { seat_arrived = now; }
                }
                if (io.magnet) {
                    Check(seat_arrived >= 0 && now - seat_arrived >= kLoadCrankSettleTime,
                          "standalone relay energizes only after the lowered crank settles");
                }
                Check(label.rfind("发射", 0) != 0 && label != "飞行" &&
                          label != "预取下一发" && sequence.Shots() == 0 && io.unlocks == 0,
                      "standalone loading never enters firing, flight or prefetch");
            }
            Check(saw_rise && saw_seat && !sequence.Busy() && sequence.Fault() == SafetyFault::None &&
                      inventory.Seated() && !inventory.Held() && inventory.Remaining() == 1 &&
                      io.state.latch_state == LatchState::Latched && Near(io.state.slider, kSliderPark) &&
                      Near(io.state.crank, kCrankRetracted) && Near(io.state.arm, Radians(2.2)) &&
                      io.arm_log == std::vector<double>{Radians(2.2)} &&
                      io.crank_log == std::vector<double>{0, kCrankSeat, 0} &&
                      io.magnet_log == std::vector<bool>{true} &&
                      sequence.LastShot().number == 0,
                  "both sides load at 2.5 degrees with the dart seated, locked and parked");
        }
    }
    for (const auto &interruption : {std::pair<int, bool>{-1, false}, {-1, true}, {1, false}, {1, true}}) {
        const int side = interruption.first;
        const bool release_pause = interruption.second;
        FakeIo io;
        io.state.latch_state = LatchState::Released;
        DartInventory inventory;
        inventory.ResetManual();
        LaunchSequence sequence(io, inventory);
        if (side > 0) {
            Check(sequence.CommandFetchTest(), "interrupted loading setup fetches the first left dart");
            RunSequence(sequence, io);
            sequence.ReleaseFetch();
        }
        Check(sequence.CommandFetchTest(), "interrupted standalone loading starts by fetching");
        RunSequence(sequence, io, 500);
        Check(sequence.CommandLoadFromFetch(), "interrupted standalone loading accepts the held dart");
        double now = 1000;
        for (int tick = 0; tick < 20000 && sequence.Busy(); ++tick) {
            io.Advance();
            sequence.Tick(now);
            now += 0.01;
            if (release_pause ? io.magnet :
                    std::string(sequence.StepName()) == "装填：慢慢抬升到磁铁正下方") {
                break;
            }
        }
        Check(sequence.Busy(), "standalone loading reaches the interruption point");
        if (release_pause) {
            Check(io.magnet, "standalone release interruption starts after magnet energizes");
            sequence.Tick(now, false);
            sequence.Tick(now + 1, true);
            Check(sequence.Fault() == SafetyFault::ReleaseInterrupted && sequence.Shots() == 0 &&
                      io.unlocks == 0 && io.hold_requested,
                  "standalone release interruption holds the slider and stops before crank retraction");
            continue;
        }
        sequence.Cancel();
        Check(inventory.Held() && inventory.HeldSide() == side && io.hold_requested && !sequence.CommandFetchTest(),
              "cancelled loading retains the held dart and prevents another fetch");
        Check(sequence.CommandLoadFromFetch(), "cancelled loading can restart from the same held inventory");
        RunSequence(sequence, io, now);
        Check(!sequence.Busy() && sequence.Fault() == SafetyFault::None && !inventory.Held() &&
                  inventory.Seated() && Near(io.state.crank, kCrankRetracted) && io.magnet &&
                  Near(io.state.slider, kSliderPark) && io.state.latch_state == LatchState::Latched &&
                  Near(io.state.arm, Radians(2.2)) &&
                  sequence.Shots() == 0 && io.unlocks == 0,
              "restarted standalone loading releases, locks and parks without firing");
    }
}

void TestInstalledStartupCanFetchFromLeft() {
    FakeIo io;
    DartInventory inventory;
    inventory.ResetSeatedHolders();
    LaunchSequence sequence(io, inventory);

    Check(inventory.Remaining() == 3 && inventory.Seated() && !inventory.Held() &&
              inventory.Has(DartLocation::LeftHolder) && inventory.Has(DartLocation::RightHolder),
          "installed startup inventory matches the three-dart loadout");
    Check(sequence.CommandFetchTest(), "installed startup can fetch the left-holder dart");
    RunSequence(sequence, io);
    Check(!sequence.Busy() && sequence.Fault() == SafetyFault::None && sequence.FetchHolding() &&
              !inventory.Held() && inventory.Remaining() == 3 &&
              io.arm_log == std::vector<double>{kFetchLeft} &&
              io.crank_log == std::vector<double>{0, kCrankFetchLeft, 0},
          "installed startup runs the left arm and crank fetch sequence");
}

void TestAutoFetchTiming() {
    for (int side : {-1, 1}) {
        for (bool prefetch : {false, true}) {
            FakeIo io;
            io.magnet = true;
            DartInventory inventory;
            if (side < 0) {
                inventory.ResetSeatedLeft();
            } else {
                inventory.ResetFull();
                Check(inventory.Fire() && inventory.Release(), "right fetch starts with an empty magnet");
            }
            if (!prefetch) { Check(inventory.Fire(), "direct loading starts with an empty seat"); }
            LaunchSequence sequence(io, inventory);
            Check(prefetch ? sequence.CommandSalvo(1) : sequence.CommandLoad(),
                  "automatic fetch starts");

            const double crank = side < 0 ? kCrankFetchLeft : kCrankFetchRight;
            double grip_started = -1;
            bool lowered = false, magnet_off_before_lower = false, lifted = false;
            for (int tick = 0; tick < 20000 && sequence.Busy(); ++tick) {
                const double now = tick * 0.01;
                io.Advance();
                sequence.Tick(now);
                const std::string step = sequence.StepName();
                if (step == "取镖：下探" && !lowered) {
                    lowered = Near(io.crank_target, crank) &&
                        Near(io.arm_target, side < 0 ? kFetchLeft : kFetchRight);
                    magnet_off_before_lower = !io.magnet;
                }
                if (step == "取镖：等磁铁吸稳") {
                    if (grip_started < 0) { grip_started = now; }
                    Check(io.CrankAt(crank) && !io.magnet && inventory.Held() &&
                              inventory.HeldSide() == side,
                          "automatic fetch holds its target with the magnet off throughout the grip wait");
                }
                if (step == "取镖：抬起") {
                    Check(grip_started >= 0 && now - grip_started >= kFetchGripTime - 1e-9,
                          "automatic fetch waits as long as the manual fetch before lifting");
                    Check(lowered && magnet_off_before_lower,
                          "automatic fetch switches the magnet off before lowering to the selected side");
                    Check(inventory.Held() && inventory.HeldSide() == side &&
                              Near(io.crank_target, kCrankRetracted) &&
                              Near(io.crank_speed_log.back(), kCrankLiftSpeed),
                          "automatic fetch records the source and lifts at the manual fetch speed");
                    lifted = true;
                    break;
                }
            }
            Check(lifted && sequence.Fault() == SafetyFault::None,
                  "automatic fetch reaches the lift without a fault");
        }
    }
}

void TestFetchTest() {
    FakeIo io;
    DartInventory inventory;
    inventory.ResetManual();
    const int remaining = inventory.Remaining();
    LaunchSequence sequence(io, inventory);
    // 同一个流程连着取两发，时间要一直往前走。
    double now = 0;
    std::vector<std::string> labels;
    const auto run = [&]() {
        labels.clear();
        std::uint32_t revision = sequence.Revision();
        for (int tick = 0; tick < 20000 && sequence.Busy(); ++tick) {
            io.Advance();
            sequence.Tick(now);
            now += 0.01;
            if (sequence.Revision() != revision) {
                revision = sequence.Revision();
                labels.emplace_back(sequence.StepName());
            }
        }
    };
    const bool starts_left = sequence.NextFetchSide() < 0;
    const bool left_accepted = sequence.CommandFetchTest();
    run();
    Check(starts_left && left_accepted && !sequence.Busy() && sequence.Fault() == SafetyFault::None,
          "the first fetch test takes the left dart without a fault");
    const std::vector<std::string> left_steps{
        "取镖试运行：磁铁断电吸持", "取镖试运行：推杆收起", "取镖试运行：摆到左侧镖座",
        "取镖试运行：左侧下探", "取镖试运行：左侧等磁铁吸稳", "取镖试运行：左侧慢慢抬起"
    };
    Check(labels == left_steps, "the fetch test lowers the crank once, grips and lifts slowly");
    Check(io.arm_log == std::vector<double>{kFetchLeft} &&
              io.crank_log == std::vector<double>{0, kCrankFetchLeft, 0} &&
              io.crank_speed_log == std::vector<double>{0, 0, kCrankLiftSpeed} &&
              io.magnet_log == std::vector<bool>{false} && !io.magnet,
          "the fetch test stays over the left seat holding the dart up with the magnet off");
    Check(sequence.FetchHolding() && sequence.NextFetchSide() > 0 && !sequence.CommandFetchTest(),
          "the next fetch waits until the operator releases the dart");
    sequence.ReleaseFetch();
    const bool right_accepted = sequence.CommandFetchTest();
    run();
    Check(right_accepted && !sequence.Busy() && sequence.Fault() == SafetyFault::None &&
              io.arm_log == std::vector<double>{kFetchLeft, kFetchRight} &&
              io.crank_log == std::vector<double>{0, kCrankFetchLeft, 0, 0, kCrankFetchRight, 0} &&
              labels.size() == 6 && labels[2] == "取镖试运行：摆到右侧镖座" &&
              labels[5] == "取镖试运行：右侧慢慢抬起",
          "after the release the next fetch takes the right dart");
    Check(sequence.FetchHolding() && sequence.NextFetchSide() < 0,
          "after the right dart the next fetch goes back to the left");
    Check(inventory.Remaining() == remaining && !inventory.Fault() && !inventory.Held(),
          "the fetch test leaves the inventory unchanged");

    FakeIo unhomed;
    unhomed.state.all_homed = false;
    DartInventory unhomed_inventory;
    unhomed_inventory.ResetManual();
    LaunchSequence arm_only(unhomed, unhomed_inventory);
    const bool arm_only_accepted = arm_only.CommandFetchTest();
    for (int tick = 0; tick < 20000 && arm_only.Busy(); ++tick) {
        unhomed.Advance();
        arm_only.Tick(tick * 0.01);
    }
    Check(arm_only_accepted && !arm_only.Busy() && arm_only.Fault() == SafetyFault::None,
          "the fetch test needs only the arm zero");

    FakeIo refused_io;
    DartInventory refused_inventory;
    LaunchSequence refused(refused_io, refused_inventory);
    const bool held_refused = !refused.CommandFetchTest();
    refused_inventory.ResetManual();
    const bool started = refused.CommandFetchTest();
    const bool busy_refused = !refused.CommandFetchTest();
    refused_io.state.motors_online = false;
    refused.Tick(0);
    Check(held_refused && started && busy_refused && refused.Fault() == SafetyFault::MotorOffline &&
              !refused.CommandFetchTest(),
          "the fetch test is refused while busy, after a fault or with a dart on the magnet");

    // 抬起到一半断力：流程停下；磁铁上可能还吸着镖，放镖以后重取同一边。
    FakeIo power_io;
    DartInventory power_inventory;
    power_inventory.ResetManual();
    LaunchSequence power(power_io, power_inventory);
    power.CommandFetchTest();
    bool power_stopped = false;
    double power_time = 0;
    for (int tick = 0; tick < 20000 && power.Busy(); ++tick) {
        power_io.Advance();
        power_time = tick * 0.01;
        power.Tick(power_time);
        if (std::string(power.StepName()) == "取镖试运行：左侧慢慢抬起") {
            const int stops = power_io.stops;
            power.Tick(power_time + 0.01, false);
            power_stopped = !power.Busy() && power.Fault() == SafetyFault::None && power_io.stops == stops + 1;
            break;
        }
    }
    Check(power_stopped && power.FetchHolding() && !power.CommandFetchTest(),
          "losing power stops the fetch test instead of pausing it");
    power.ReleaseFetch();
    Check(power.NextFetchSide() < 0 && power.CommandFetchTest(),
          "a fetch stopped after the grip retries the same side once the dart is released");

    // 下探以前就取消：磁铁没碰到镖，马上可以重新开始。
    FakeIo early_io;
    DartInventory early_inventory;
    early_inventory.ResetManual();
    LaunchSequence early(early_io, early_inventory);
    early.CommandFetchTest();
    for (int tick = 0; tick < 10; ++tick) {
        early_io.Advance();
        early.Tick(tick * 0.01);
    }
    const bool early_busy = early.Busy();
    early.Cancel();
    Check(early_busy && !early.Busy() && early.Fault() == SafetyFault::None && !early.FetchHolding() &&
              early.CommandFetchTest(),
          "a fetch cancelled before the crank reaches the dart can start again at once");

    FakeIo blocked_io;
    blocked_io.blocked = true;
    DartInventory blocked_inventory;
    blocked_inventory.ResetManual();
    LaunchSequence blocked(blocked_io, blocked_inventory);
    blocked.CommandFetchTest();
    for (int tick = 0; tick < 20000 && blocked.Busy(); ++tick) {
        blocked_io.Advance();
        blocked.Tick(tick * 0.01);
    }
    Check(!blocked.Busy() && blocked.Fault() == SafetyFault::Timeout,
          "a stuck crank ends the fetch test with a timeout");
}

void TestArmLowSpeedFeedback() {
    // 11-14 02:14 追踪 44.260~44.288 s：持续向中间点动 1.86°/s，rpm 为 0、-5、0。
    // 先在静摩擦下积累目标滞后，再注入该反馈片段；同时覆盖两侧与电机镜像方向。
    for (int side : {-1, 1}) {
        for (int motor : {-1, 1}) {
            auto config = ArmAxisConfig();
            config.counts_per_unit *= motor;
            MotorAxis axis(config);
            const double start = side * Radians(17.842);
            axis.Feedback(axis.PositionToCounts(start), 0);
            Check(axis.HomeAt(start) && axis.Jog(-side * Radians(1.86)),
                  "low-speed feedback regression starts an inward jog");
            int before = 0;
            for (int i = 0; i < 700; ++i) { before = axis.Update(0.001, true, true); }
            axis.Feedback(axis.PositionToCounts(side * Radians(17.710)), -side * motor * 5);
            const int pulse = axis.Update(0.001, true, true);
            bool inward = side * motor * pulse < 0;
            for (int i = 1; i < 14; ++i) {
                if (side * motor * axis.Update(0.001, true, true) >= 0) { inward = false; }
            }
            axis.Feedback(axis.PositionToCounts(side * Radians(17.666)), 0);
            const int after = axis.Update(0.001, true, true);
            Check(side * motor * before < 0 && inward && side * motor * after < 0,
                  "a brief five-rpm feedback pulse does not reverse the low-speed inward drive");
            Check(std::abs(pulse - before) < 1000,
                  "low-speed feedback does not switch a full friction-current step");
        }
    }
}

void TestArmLowSpeedMotion() {
    for (int side : {-1, 1}) {
        for (double start : {18.0, 28.0, 33.0}) {
            for (double rate : {Radians(1.86), Radians(3.81)}) {
                ArmPlant model{0.013, 0.95, 0.45, 0.35};
                model.angle = side * Radians(start);
                ArmRig rig(model);
                rig.Run(2, -side * rate);
                const double from = rig.plant.angle;
                int largest_step = 0, previous = rig.applied;
                for (int i = 0; i < 6000; ++i) {
                    rig.Tick(-side * rate);
                    largest_step = std::max(largest_step, std::abs(rig.applied - previous));
                    previous = rig.applied;
                }
                const double travel = side * (from - rig.plant.angle);
                Check(!rig.plant.hit && travel > rate * 6 * 0.5 && travel < rate * 6 * 1.5,
                      "small inward stick inputs keep moving through the reported jitter bands");
                if (largest_step >= kArmJogFrictionCurrent / 2) {
                    std::fprintf(stderr, "Low-speed model side=%d start=%.0f rate=%.2f current_step=%d\n",
                                 side, start, rate * 180 / kPi, largest_step);
                }
                Check(largest_step < kArmJogFrictionCurrent / 2,
                      "steady low-speed inward motion avoids abrupt friction-current steps");
            }
        }
    }
}

void TestArmInwardRelease() {
    // 11-14：从取镖位向中间点动后松手，自行移动会把镖带进发射路径。
    // 复用既有受力模型，包含编码器/rpm 量化、1 ms 电流延迟、静摩擦和堵转保护。
    for (double inertia : {0.01, 0.03}) {
        for (int direction : {-1, 1}) {
            for (double rate : {0.05, 0.1, 0.2}) {
                ArmRig rig(ArmPlant{inertia, 0.95, 0.45, 0.35});
                rig.stick = false;
                const double seat = direction > 0 ? kFetchRight : kFetchLeft;
                Check(rig.axis.MoveTo(seat, kArmAutoSpeed), "release regression starts an automatic fetch move");
                for (int i = 0; i < 6000 && rig.axis.Moving(); ++i) { rig.Tick(0); }
                Check(!rig.axis.Moving() && std::fabs(rig.plant.angle - seat) < Radians(1),
                      "release regression reaches the fetch seat");
                rig.stick = true;
                rig.Run(2, 0);
                rig.Run(1, -direction * rate);
                const double released = rig.plant.angle;
                double drift = 0;
                for (int i = 0; i < 12000; ++i) {
                    rig.Tick(0);
                    drift = std::fmax(drift, std::fabs(rig.plant.angle - released));
                }
                Check(!rig.plant.hit && drift < Radians(0.5),
                      "an inward jog released after fetching holds within half a degree for twelve seconds");
            }
        }
    }
}

void TestArmPlantModel() {
    for (double inertia : {0.01, 0.03}) {
        for (int direction : {-1, 1}) {
            const double limit = direction > 0 ? kArmMax : kArmMin;
            const double seat = direction > 0 ? kFetchRight : kFetchLeft;
            // 无力时停在 21°~31°、1.0 A 推不到镖座，都说明重力和摩擦都不小。
            const ArmPlant loaded{inertia, 1.0, 0.55, 0.47};
            ArmRig push(loaded);
            push.Run(0.3, 0);
            double peak = -1, beyond = -1, swing = 0;
            for (int i = 0; i < 4000; ++i) {
                push.Tick(direction * kArmSpeed);
                const double outward = direction * push.plant.angle;
                peak = std::fmax(peak, outward);
                beyond = std::fmax(beyond, outward - direction * limit);
                if (peak >= direction * limit - Radians(2)) { swing = std::fmax(swing, peak - outward); }
            }
            Check(!push.plant.hit && beyond < Radians(1.5) && swing < Radians(0.5),
                  "a loaded arm pushed into the soft limit stays near it without swinging back");
            const double released = push.plant.angle;
            double drift = 0;
            for (int i = 0; i < 5000; ++i) {
                push.Tick(0);
                drift = std::fmax(drift, std::fabs(push.plant.angle - released));
            }
            Check(drift < Radians(0.5), "a loaded arm released at the soft limit stays put for 5 s");

            ArmRig fetch(loaded);
            fetch.Run(0.3, 0);
            for (int i = 0; i < 8000 && direction * fetch.plant.angle < direction * seat; ++i) {
                fetch.Tick(direction * 0.67);
            }
            const double at_seat = fetch.plant.angle;
            fetch.Run(0.5, 0);
            const double settled = fetch.plant.angle;
            drift = 0;
            for (int i = 0; i < 5000; ++i) {
                fetch.Tick(0);
                drift = std::fmax(drift, std::fabs(fetch.plant.angle - settled));
            }
            Check(direction * (settled - at_seat) > -Radians(0.5) &&
                      std::fabs(settled - at_seat) < Radians(1.0) && drift < Radians(0.5),
                  "a loaded arm released at its fetch seat does not slide back");

            ArmRig blocked(loaded);
            blocked.plant.obstacle = direction * Radians(30);
            blocked.plant.obstacle_side = direction;
            blocked.Run(3.3, direction * kArmSpeed);
            blocked.plant.obstacle_side = 0;
            beyond = -1;
            for (int i = 0; i < 3000; ++i) {
                blocked.Tick(direction * kArmSpeed);
                beyond = std::fmax(beyond, direction * (blocked.plant.angle - limit));
            }
            Check(!blocked.plant.hit && beyond < Radians(2),
                  "an arm freed from an obstacle while pushed does not overrun the soft limit");

            // 在镖座松手后用约 0.3 的摇杆量（约 8°/s）往回拉 2 s：不该突然一冲，也要真的动。
            // 重力和摩擦按 2026-11-12 22:34 实车追踪拟合（重力约 0.95 N·m，静/动摩擦约 0.45/0.35 N·m）。
            const ArmPlant sticky{inertia, 0.95, 0.45, 0.35};
            ArmRig back(sticky);
            back.Run(0.3, 0);
            for (int i = 0; i < 8000 && direction * back.plant.angle < direction * seat; ++i) {
                back.Tick(direction * 0.67);
            }
            back.Run(2.0, 0);
            const double rate = std::pow((0.3 - kStickDeadband) / (1 - kStickDeadband), 2) * kArmSpeed;
            const double from = back.plant.angle;
            double fastest = 0;
            for (int i = 0; i < 2000; ++i) {
                back.Tick(-direction * rate);
                fastest = std::fmax(fastest, std::fabs(back.plant.speed));
            }
            const double moved = direction * (from - back.plant.angle);
            Check(!back.plant.hit && fastest < 4 * rate && moved > 0.5 * rate * 2.0 && moved < 1.5 * rate * 2.0,
                  "pulling a loaded arm back from its seat with a small stick moves steadily without a lurch");
        }
    }
    // 带镖时重力可能比 2026-11-12 22:34 追踪拟合的约 0.95 N·m 大：按 1.3 N·m、摩擦按实测 0.45/0.35 N·m，
    // 推过镖座松手以后要停在镖座外侧。
    for (double inertia : {0.01, 0.03}) {
        for (int direction : {-1, 1}) {
            const double seat = direction > 0 ? kFetchRight : kFetchLeft;
            ArmRig heavy(ArmPlant{inertia, 1.3, 0.45, 0.35});
            heavy.Run(0.3, 0);
            for (int i = 0; i < 8000 && direction * heavy.plant.angle < direction * seat + Radians(1.5); ++i) {
                heavy.Tick(direction * 0.67);
            }
            heavy.Run(0.5, 0);
            const double settled = heavy.plant.angle;
            double drift = 0;
            for (int i = 0; i < 5000; ++i) {
                heavy.Tick(0);
                drift = std::fmax(drift, std::fabs(heavy.plant.angle - settled));
            }
            Check(!heavy.plant.hit && drift < Radians(0.5) && direction * settled > direction * seat,
                  "a heavy arm released past its fetch seat stays there with the cool-motor limit");
        }
    }
    // 无摩擦、惯量偏大的悲观假设：只要求不碰硬挡、越过软限位不超过 2°。
    // 右镖座 48° 要约 1.06 A 才托得住，就算没有摩擦，重力也不小于约 1.06 N·m。
    for (int direction : {-1, 1}) {
        const double limit = direction > 0 ? kArmMax : kArmMin;
        ArmRig loose(ArmPlant{0.06, 1.1, 0, 0});
        loose.Run(0.3, 0);
        double beyond = -1;
        for (int i = 0; i < 9000; ++i) {
            loose.Tick(i < 4000 ? direction * kArmSpeed : 0);
            beyond = std::fmax(beyond, direction * (loose.plant.angle - limit));
        }
        Check(!loose.plant.hit && beyond < Radians(2),
              "a heavy frictionless arm never reaches the hard stop from a full-stick push");
    }
}

void TestHomeAtAndRebase() {
    auto hold_config = SliderConfig();
    hold_config.hold_on_release = true;
    const double p0 = 0.1, p1 = 0.2;
    MotorAxis without_stop(hold_config);
    without_stop.Feedback(12345, 0);
    const bool first_homed = without_stop.HomeAt(p0);
    without_stop.Feedback(without_stop.PositionToCounts(p1), 0);
    const bool first_jogged = without_stop.Jog(0);
    Check(first_homed && first_jogged && Near(without_stop.Target(), p0),
          "absolute home without stop keeps the startup target after feedback moves");

    MotorAxis with_stop(hold_config);
    with_stop.Feedback(12345, 0);
    const bool second_homed = with_stop.HomeAt(p0);
    with_stop.Stop();
    with_stop.Feedback(with_stop.PositionToCounts(p1), 0);
    const bool second_jogged = with_stop.Jog(0);
    const bool holds_current = Near(with_stop.Target(), p1);
    with_stop.Stop();
    with_stop.Feedback(with_stop.PositionToCounts(kSliderTop + 0.05), 0);
    const bool outside_jogged = with_stop.Jog(0);
    Check(second_homed && second_jogged && holds_current && outside_jogged &&
              Near(with_stop.Target(), kSliderTop),
          "stop after absolute home holds the current position, clamped to the soft limit");

    MotorAxis axis(SliderConfig());
    Check(!axis.HomeAt(0.1) && !axis.Homed(), "absolute home needs feedback");
    axis.Feedback(12345, 0);
    Check(!axis.HomeAt(kNan) && !axis.Homed(), "absolute home rejects invalid position");
    for (double position : {-0.2, 0.1}) {
        Check(axis.HomeAt(position) && axis.Homed() && Near(axis.Position(), position) &&
              Near(axis.Target(), position), "absolute home sets position and target");
        Check(axis.Update(0.001, true, true) == 0, "absolute home creates no motion");
        Check(axis.SetTarget(position + 0.01) && axis.Update(0.001, true, true) > 0,
              "absolute home enables position targets");
    }
    axis.MarkFault();
    Check(!axis.HomeAt(0.1) && axis.State() == HomeState::Failed, "failed axis rejects absolute home");
    axis.ClearFault();
    Check(!axis.HomeAt(0.1), "fault recovery requires fresh feedback");
    axis.Feedback(23456, 0);
    Check(axis.HomeAt(-0.1), "absolute home recovers after clearing fault");
    Check(axis.Update(0.001, true, false) == 0 && !axis.Homed(), "absolute axis loses home offline");
    Check(!axis.HomeAt(0.2), "offline absolute axis cannot use stale feedback");
    axis.Feedback(34567, 0);
    Check(axis.HomeAt(0.2) && Near(axis.Position(), 0.2) && axis.Update(0.001, true, true) == 0,
          "reconnected absolute axis homes without movement");

    MotorAxis below(SliderConfig());
    below.Feedback(12345, 0);
    const bool below_homed = below.HomeAt(kSliderBottom - 0.05);
    below.Jog(0);
    Check(below_homed && below.Update(0.001, true, true) == 0,
          "jogging outside the soft limit does not drag the axis back");
    below.Jog(-0.05);
    Check(below.Update(0.001, true, true) == 0,
          "jogging further outside the soft limit is refused");
    below.Jog(0.05);
    Check(below.Update(0.001, true, true) > 0,
          "jogging back toward the soft limit range is allowed");

    MotorAxis above(SliderConfig());
    above.Feedback(12345, 0);
    const bool above_homed = above.HomeAt(kSliderTop + 0.05);
    above.Jog(0);
    const int above_stopped = above.Update(0.001, true, true);
    above.Jog(0.05);
    const int above_outward = above.Update(0.001, true, true);
    above.Jog(-0.05);
    Check(above_homed && above_stopped == 0 && above_outward == 0 &&
              above.Update(0.001, true, true) < 0,
          "above the upper soft limit jogging only moves back down");

    // 接近软限位时按距离减速，不再按一拍走到限位（那样等于增益 1/dt 的位置环，摆臂在限位上猛抖）。
    MotorAxis far(SliderConfig());
    far.Feedback(12345, 0);
    const bool far_homed = far.HomeAt(kSliderTop - 0.1);
    far.Jog(0.05);
    const int far_out = far.Update(0.001, true, true);
    MotorAxis near(SliderConfig());
    near.Feedback(12345, 0);
    const bool near_homed = near.HomeAt(kSliderTop - 0.001);
    near.Jog(0.05);
    const int near_out = near.Update(0.001, true, true);
    Check(far_homed && near_homed && near_out > 0 && near_out * 5 < far_out,
          "jogging slows down close to the soft limit");
    MotorAxis at_limit(SliderConfig());
    at_limit.Feedback(12345, 0);
    const bool at_limit_homed = at_limit.HomeAt(kSliderTop);
    at_limit.Jog(0.05);
    Check(at_limit_homed && at_limit.Update(0.001, true, true) == 0,
          "jogging stops at the soft limit");

    SliderPair pair;
    Check(!pair.Update(0.1, 0.12) && pair.Fault(), "slider sync fault before rebase");
    Check(!pair.Rebase(kNan, 0.12) && !pair.Rebase(0.1, kNan) && pair.Fault(),
          "invalid rebase preserves sync fault");
    Check(pair.Rebase(0.1, 0.12) && !pair.Fault() && pair.Update(0.1, 0.12),
          "rebase accepts current mismatch and clears fault");
    Check(pair.Update(0.2, 0.22) && pair.Update(0.2, 0.2249), "rebased pair tracks relative mismatch");
    Check(!pair.Update(0.2, 0.2251) && pair.Fault(), "rebased pair still detects increasing mismatch");
    Check(pair.Rebase(0.2, 0.22) && !pair.Update(0.2, 0.2149), "rebased pair detects opposite drift");
    Check(pair.Rebase(kSliderTop, kSliderTop) && pair.Update(kSliderTop, kSliderTop),
          "both homed sliders rebase to their new coordinates");

    const double return_time = (kSliderPark - kCockPosition) / kSliderMoveSpeed + 1;
    Check(return_time < kReturnTimeout && return_time < kPressTimeout,
          "default slider speed fits return and press timeouts with margin");
    Check((kSliderPark - kProbePosition) / kSliderMoveSpeed + 1 < kReturnTimeout,
          "default slider speed fits probe return timeout with margin");
}
}

// ---- 阶段 3c：比赛流程 ----
RefereeInput MatchReferee(Stage stage, double remaining = 300, bool gate_open = false) {
    RefereeInput referee;
    referee.online = true;
    referee.stage = stage;
    referee.stage_remaining = static_cast<std::uint16_t>(remaining);
    referee.gate_open = gate_open;
    return referee;
}

MatchMechanism ReadyMechanism() {
    MatchMechanism mechanism;
    mechanism.slider_homed = mechanism.aim_homed = mechanism.all_homed = true;
    mechanism.motors_online = true;
    mechanism.seated = true;
    mechanism.darts = 1;
    return mechanism;
}

RemoteInput MatchRemote(bool online, Switch right = Switch::Middle) {
    RemoteInput remote;
    remote.online = online;
    remote.right = right;
    return remote;
}

// 一个控制周期：遥控器先映射出命令，比赛流程再改写，顺序和适配层一致。
ModeCommand MatchTick(MatchFlow &flow, ModeLogic &mode, const RemoteInput &remote,
                      const RefereeInput &referee, const MatchMechanism &mechanism) {
    ModeCommand command = mode.Update(remote, referee, 0.01);
    flow.Update(command, remote, referee, mechanism, true, 0.01);
    return command;
}

const std::array<Stage, 7> kAllStages{{Stage::Unknown, Stage::NotStarted, Stage::Preparing,
                                       Stage::SelfCheck, Stage::Countdown, Stage::InMatch,
                                       Stage::Settlement}};

void TestMatchPredicates() {
    RefereeInput referee = MatchReferee(Stage::InMatch);
    Check(!MatchFlow::RemoteOptional(false, referee), "remote stays required when no referee was ever seen");
    for (Stage stage : kAllStages) {
        referee = MatchReferee(stage);
        const bool match = stage == Stage::InMatch || stage == Stage::Settlement;
        Check(MatchFlow::RemoteOptional(true, referee) == match,
              "remote is optional only during the match and settlement");
        const bool allowed = stage == Stage::NotStarted || stage == Stage::InMatch;
        Check(MatchFlow::LaunchAllowed(false, referee), "launch is allowed when no referee was ever seen");
        Check(MatchFlow::LaunchAllowed(true, referee) == allowed,
              "launch is allowed only in the not-started and match stages");
        referee.online = false;
        Check(!MatchFlow::RemoteOptional(true, referee) && !MatchFlow::LaunchAllowed(true, referee),
              "an offline referee neither frees the remote nor allows launch");
    }
    for (SafetyFault fault : {SafetyFault::Timeout, SafetyFault::ProbeFailed, SafetyFault::LatchFailed,
                              SafetyFault::PressBlocked, SafetyFault::NoBottom, SafetyFault::GateClosed,
                              SafetyFault::NotAimed, SafetyFault::NotParked, SafetyFault::RemoteOffline,
                              SafetyFault::MotorOffline, SafetyFault::RefereeOffline}) {
        Check(MatchFlow::Recoverable(fault), "transient cocking and firing faults may auto reset");
    }
    for (SafetyFault fault : {SafetyFault::None, SafetyFault::NotHomed, SafetyFault::NotLatched,
                              SafetyFault::CrankNotRetracted, SafetyFault::ArmInPath, SafetyFault::SliderSync,
                              SafetyFault::NoDarts, SafetyFault::QueueOverflow, SafetyFault::InvalidInput,
                              SafetyFault::HomeOverrun, SafetyFault::OutOfMatch, SafetyFault::ReleaseInterrupted}) {
        Check(!MatchFlow::Recoverable(fault), "faults that need a person never auto reset");
    }
}

void TestMatchOutsideMatch() {
    MatchMechanism idle = ReadyMechanism();
    MatchMechanism cocked = idle;
    cocked.latch = LatchState::Latched;
    {
        // 没收到过裁判系统：什么都不改，保持调试行为。
        MatchFlow flow;
        ModeCommand command;
        command.mode = Mode::Manual;
        command.slider_rate = 0.05;
        command.cock_request = command.fire = command.stop_sequence = true;
        flow.Update(command, MatchRemote(true), MatchReferee(Stage::InMatch), idle, false, 0.01);
        Check(command.mode == Mode::Manual && Near(command.slider_rate, 0.05) && command.cock_request &&
                  command.fire && command.stop_sequence && !command.match_override && !command.cock_refused &&
                  !command.fire_refused && !command.estop && !flow.Overriding(),
              "without a referee the match flow changes nothing");
    }
    {
        // “未开始”阶段：留给调试，不限制。
        MatchFlow flow;
        ModeCommand command;
        command.mode = Mode::Manual;
        command.cock_request = command.fire = command.salvo = true;
        flow.Update(command, MatchRemote(true), MatchReferee(Stage::NotStarted), idle, true, 0.01);
        Check(command.cock_request && command.fire && command.salvo && !command.cock_refused &&
                  !command.fire_refused && !command.match_override,
              "the not-started stage stays unrestricted for debugging");
    }
    for (Stage stage : {Stage::Preparing, Stage::SelfCheck, Stage::Countdown, Stage::Unknown}) {
        MatchFlow flow;
        ModeCommand command;
        command.mode = Mode::Manual;
        command.home_aim = command.home_slider = command.cock_request = command.fire = command.salvo = true;
        flow.Update(command, MatchRemote(true), MatchReferee(stage), idle, true, 0.01);
        Check(!command.cock_request && command.cock_refused && !command.fire && !command.salvo &&
                  command.fire_refused,
              "cocking and firing are refused before the match and during settlement checks");
        Check(command.mode == Mode::Manual && command.home_aim && command.home_slider && !command.match_override &&
                  !command.estop && !command.cocked_warning,
              "before the match the remote keeps its debug behaviour, homing included");
        ModeCommand decock;
        decock.cock_request = true;
        flow.Update(decock, MatchRemote(true), MatchReferee(stage), cocked, true, 0.01);
        Check(decock.cock_request && !decock.cock_refused && decock.cocked_warning && !decock.auto_decock &&
                  !decock.auto_cock,
              "a launcher found cocked before the match keeps the decock gesture and only warns");
        MatchMechanism running = cocked;
        running.busy = true;
        ModeCommand cancel;
        flow.Update(cancel, MatchRemote(true), MatchReferee(stage), running, true, 0.01);
        Check(cancel.stop_sequence, "a running cock or fire sequence is cancelled before the match");
        running.decocking = true;
        ModeCommand keep;
        flow.Update(keep, MatchRemote(true), MatchReferee(stage), running, true, 0.01);
        Check(!keep.stop_sequence, "a running decock is left alone before the match");
    }
}

void TestMatchTakeover() {
    MatchMechanism cocked = ReadyMechanism();
    cocked.latch = LatchState::Latched;
    const RefereeInput match = MatchReferee(Stage::InMatch, 300);
    {
        // 遥控器不在线：比赛流程照常，不会停流程。
        MatchFlow flow;
        ModeLogic mode(true);
        ModeCommand command = MatchTick(flow, mode, MatchRemote(false), match, cocked);
        Check(command.match_override && command.mode == Mode::Automatic && !command.stop_sequence &&
                  command.leave_manual && !command.estop && flow.Overriding(),
              "an offline remote neither stops the match flow nor powers it down");
        command = MatchTick(flow, mode, MatchRemote(false), match, cocked);
        Check(!command.leave_manual, "leave_manual is sent only on the first taken-over tick");
    }
    {
        // 遥控器在线、手动档、满杆、拨轮：全部不理。
        MatchFlow flow;
        ModeLogic mode(true);
        RemoteInput remote = MatchRemote(true, Switch::Middle);
        remote.left = Switch::Middle;
        remote.left_x = 0.8;
        remote.right_y = 0.8;
        remote.wheel = 1;
        bool ignored = true;
        for (int tick = 0; tick < 300; ++tick) {
            const ModeCommand command = MatchTick(flow, mode, remote, match, cocked);
            ignored = ignored && command.mode == Mode::Automatic && command.slider_rate == 0 &&
                command.lock_rate == 0 && command.pitch_rate == 0 && command.yaw_rate == 0 &&
                !command.home_aim && !command.home_slider && !command.cock_request && !command.magnet_toggle &&
                !command.fire && !command.salvo && !command.estop && !command.stop_sequence;
        }
        Check(ignored, "sticks wheel and switches are ignored during the match");
    }
    {
        MatchFlow flow;
        ModeLogic mode(true);
        RemoteInput remote = MatchRemote(true, Switch::Middle);
        remote.left = Switch::Down;
        remote.wheel = 1;
        bool ignored = true;
        for (int tick = 0; tick < 300; ++tick) {
            ignored = ignored && !MatchTick(flow, mode, remote, match, cocked).fetch_request;
        }
        Check(ignored, "the fetch request is ignored during the match");
    }
    {
        // 开赛时右拨杆本来就在下，不算急停；离开再拨到下才算。
        MatchFlow flow;
        ModeLogic mode(true);
        MatchTick(flow, mode, MatchRemote(true, Switch::Down), MatchReferee(Stage::Countdown), cocked);
        ModeCommand command = MatchTick(flow, mode, MatchRemote(true, Switch::Down), match, cocked);
        Check(!command.estop && command.mode == Mode::Automatic,
              "a switch already down at the start is not an emergency stop");
        MatchTick(flow, mode, MatchRemote(true, Switch::Middle), match, cocked);
        command = MatchTick(flow, mode, MatchRemote(true, Switch::Down), match, cocked);
        Check(command.estop && command.mode == Mode::Powerless && command.stop_sequence &&
                  !command.auto_decock && !command.fire && flow.EmergencyStop(),
              "moving the switch down after the start is an emergency stop");
        bool still = true;
        for (int tick = 0; tick < 110; ++tick) {
            command = MatchTick(flow, mode, MatchRemote(true, Switch::Down), match, cocked);
            still = still && command.estop && command.mode == Mode::Powerless;
        }
        Check(still, "the emergency stop stays latched while the switch is held down");
        command = MatchTick(flow, mode, MatchRemote(true, Switch::Middle), match, cocked);
        Check(command.fault_reset && !command.estop && command.mode == Mode::Automatic,
              "holding down one second then back to middle clears the emergency stop");
    }
    {
        // 遥控器比赛中途才上线、拨杆就在下：按急停处理。
        MatchFlow flow;
        ModeLogic mode(true);
        MatchTick(flow, mode, MatchRemote(false), match, cocked);
        const ModeCommand command = MatchTick(flow, mode, MatchRemote(true, Switch::Down), match, cocked);
        Check(command.estop && command.mode == Mode::Powerless,
              "a remote that comes online mid-match with the switch down is an emergency stop");
    }
    {
        // 开赛前拨到下不是急停，也不会带进比赛。
        MatchFlow flow;
        ModeLogic mode(true);
        MatchTick(flow, mode, MatchRemote(true, Switch::Middle), MatchReferee(Stage::Preparing), cocked);
        ModeCommand command = MatchTick(flow, mode, MatchRemote(true, Switch::Down), MatchReferee(Stage::Preparing), cocked);
        Check(!command.estop && command.mode == Mode::Powerless && !command.match_override,
              "switching down before the match is plain powerless, not an emergency stop");
        command = MatchTick(flow, mode, MatchRemote(true, Switch::Down), match, cocked);
        Check(!command.estop && command.mode == Mode::Automatic,
              "the match flow runs even though the switch was left down before the start");
    }
    {
        // 结算时接管只为退膛：没有要退的膛，遥控器照常。
        MatchFlow flow;
        MatchMechanism idle = ReadyMechanism();
        ModeCommand command;
        command.mode = Mode::Manual;
        command.slider_rate = 0.05;
        command.fire = command.cock_request = true;
        flow.Update(command, MatchRemote(true), MatchReferee(Stage::Settlement), idle, true, 0.01);
        Check(!command.match_override && command.mode == Mode::Manual && Near(command.slider_rate, 0.05) &&
                  !command.fire && command.fire_refused && !command.cock_request && command.cock_refused,
              "settlement without a cocked launcher leaves the remote alone but refuses cocking and firing");
        // 上着膛：接管并退膛，遥控器不在线也一样。
        ModeCommand decock;
        decock.stop_sequence = true;
        flow.Update(decock, MatchRemote(false), MatchReferee(Stage::Settlement), cocked, true, 0.01);
        Check(decock.match_override && decock.mode == Mode::Automatic && decock.auto_decock && !decock.stop_sequence,
              "settlement with a cocked launcher decocks immediately even with the remote offline");
        MatchMechanism running = cocked;
        running.busy = true;
        ModeCommand cancel;
        flow.Update(cancel, MatchRemote(false), MatchReferee(Stage::Settlement), running, true, 0.01);
        Check(cancel.stop_sequence && !cancel.auto_decock, "settlement cancels a running cock or fire sequence");
        running.decocking = true;
        ModeCommand keep;
        flow.Update(keep, MatchRemote(false), MatchReferee(Stage::Settlement), running, true, 0.01);
        Check(!keep.stop_sequence && keep.match_override && !keep.auto_decock,
              "settlement lets a running decock finish");
    }
}

// 在 ticks 个周期里统计比赛流程发出某个请求的次数；每个周期 0.01 s。
template <typename Pick>
int CountRequests(MatchFlow &flow, const RemoteInput &remote, const RefereeInput &referee,
                  const MatchMechanism &mechanism, int ticks, Pick pick) {
    int count = 0;
    for (int tick = 0; tick < ticks; ++tick) {
        ModeCommand command;
        flow.Update(command, remote, referee, mechanism, true, 0.01);
        if (pick(command)) { ++count; }
    }
    return count;
}

void TestMatchRequests() {
    const RemoteInput offline = MatchRemote(false);
    const auto home_slider = [](const ModeCommand &c) { return c.auto_home_slider; };
    const auto home_aim = [](const ModeCommand &c) { return c.auto_home_aim; };
    const auto cock = [](const ModeCommand &c) { return c.auto_cock; };
    const auto decock = [](const ModeCommand &c) { return c.auto_decock; };
    const auto fire = [](const ModeCommand &c) { return c.fire; };
    const auto anything = [](const ModeCommand &c) {
        return c.auto_home_slider || c.auto_home_aim || c.auto_cock || c.auto_decock || c.fire || c.auto_reset;
    };
    {
        // 没回零：自动回零，被拒绝才隔 2 s 重发；正在回零或流程在跑就不发；回零前不上膛。
        MatchMechanism m = ReadyMechanism();
        m.slider_homed = m.aim_homed = m.all_homed = false;
        MatchFlow flow;
        ModeCommand first;
        flow.Update(first, offline, MatchReferee(Stage::InMatch), m, true, 0.01);
        Check(first.auto_home_slider && first.auto_home_aim && !first.auto_cock,
              "the match start homes axes that are not homed yet");
        MatchFlow again;
        Check(CountRequests(again, offline, MatchReferee(Stage::InMatch), m, 250, home_slider) == 2,
              "a refused homing request repeats only every two seconds");
        m.aim_homed = true;
        MatchFlow slider_only;
        ModeCommand partial;
        slider_only.Update(partial, offline, MatchReferee(Stage::InMatch), m, true, 0.01);
        Check(partial.auto_home_slider && !partial.auto_home_aim, "only the axes that are not homed are homed");
        m.homing = true;
        MatchFlow homing;
        Check(CountRequests(homing, offline, MatchReferee(Stage::InMatch), m, 300, anything) == 0,
              "nothing is requested while an axis is homing");
        m = ReadyMechanism();
        m.slider_homed = m.aim_homed = false;
        m.busy = true;
        MatchFlow busy;
        Check(CountRequests(busy, offline, MatchReferee(Stage::InMatch), m, 300, anything) == 0,
              "nothing is requested while a sequence runs");
        m = ReadyMechanism();
        m.slider_homed = m.aim_homed = false;
        MatchFlow aim;
        Check(CountRequests(aim, offline, MatchReferee(Stage::InMatch), m, 10, home_aim) == 1,
              "the aim axes are homed too");
    }
    {
        // 上膛：回零好、有镖、剩余时间够。
        MatchMechanism m = ReadyMechanism();
        MatchFlow flow;
        Check(CountRequests(flow, offline, MatchReferee(Stage::InMatch, 300), m, 250, cock) == 2,
              "an uncocked launcher with a dart is cocked, and a refused request repeats after two seconds");
        const double cutoff = kMatchCockCutoff;
        MatchFlow late;
        Check(CountRequests(late, offline, MatchReferee(Stage::InMatch, cutoff), m, 10, cock) == 0,
              "no cocking is started once less than the cutoff time remains");
        MatchFlow just;
        Check(CountRequests(just, offline, MatchReferee(Stage::InMatch, cutoff + 1), m, 10, cock) == 1,
              "cocking is still started just above the cutoff time");
        m.darts = 0;
        MatchFlow empty;
        Check(CountRequests(empty, offline, MatchReferee(Stage::InMatch, 300), m, 10, anything) == 0,
              "an empty launcher is never cocked again");
        m = ReadyMechanism();
        m.latch = LatchState::Released;
        MatchFlow released;
        Check(CountRequests(released, offline, MatchReferee(Stage::InMatch, 300), m, 10, cock) == 1,
              "a released launcher with a dart is cocked");
    }
    {
        // 发射：上了膛、闸门全开、镖在位。
        MatchMechanism m = ReadyMechanism();
        m.latch = LatchState::Latched;
        MatchFlow closed;
        Check(CountRequests(closed, offline, MatchReferee(Stage::InMatch, 300, false), m, 300, anything) == 0,
              "a cocked launcher waits while the gate is closed");
        MatchFlow open;
        Check(CountRequests(open, offline, MatchReferee(Stage::InMatch, 300, true), m, 250, fire) == 2,
              "a cocked launcher fires when the gate is open and a refused request repeats after two seconds");
        MatchFlow last;
        const int last_requests = CountRequests(last, offline, MatchReferee(Stage::InMatch, 5, true), m, 10, fire);
        Check(last_requests == 1, "firing wins over decocking in the last seconds when the gate is open");
        MatchMechanism unseated = m;
        unseated.seated = false;
        MatchFlow no_dart;
        Check(CountRequests(no_dart, offline, MatchReferee(Stage::InMatch, 300, true), unseated, 10, anything) == 0,
              "no dart on the launcher means no shot");
        MatchMechanism busy = m;
        busy.busy = true;
        MatchFlow running;
        Check(CountRequests(running, offline, MatchReferee(Stage::InMatch, 300, true), busy, 10, anything) == 0,
              "no shot is requested while a sequence runs");
    }
    {
        // 退膛：快结束了还上着膛、闸门没开。
        MatchMechanism m = ReadyMechanism();
        m.latch = LatchState::Latched;
        const double lead = kMatchDecockLead;
        MatchFlow edge;
        Check(CountRequests(edge, offline, MatchReferee(Stage::InMatch, lead), m, 10, decock) == 1,
              "a cocked launcher is decocked once the lead time is reached");
        MatchFlow early;
        Check(CountRequests(early, offline, MatchReferee(Stage::InMatch, lead + 1), m, 10, decock) == 0,
              "a cocked launcher keeps waiting just before the lead time");
        MatchMechanism unseated = m;
        unseated.seated = false;
        MatchFlow stuck;
        Check(CountRequests(stuck, offline, MatchReferee(Stage::InMatch, 10, true), unseated, 10, decock) == 1,
              "a cocked launcher that cannot fire is decocked even with the gate open");
    }
}

void TestMatchFaults() {
    const RefereeInput match = MatchReferee(Stage::InMatch, 300);
    const auto reset = [](const ModeCommand &c) { return c.auto_reset; };
    const auto anything = [](const ModeCommand &c) {
        return c.auto_home_slider || c.auto_home_aim || c.auto_cock || c.auto_decock || c.fire;
    };
    MatchMechanism faulted = ReadyMechanism();
    faulted.fault = SafetyFault::Timeout;
    {
        MatchFlow flow;
        Check(CountRequests(flow, MatchRemote(false), match, faulted, 1000, reset) == kMatchAutoRetries &&
                  flow.Retries() == kMatchAutoRetries,
              "with the remote offline a recoverable fault is reset a limited number of times");
        MatchFlow wait;
        Check(CountRequests(wait, MatchRemote(false), match, faulted, static_cast<int>(kMatchRetryDelay * 100) - 5, reset) == 0,
              "the automatic reset waits for the machine to settle");
        MatchFlow silent;
        Check(CountRequests(silent, MatchRemote(false), match, faulted, 1000, anything) == 0,
              "a faulted machine requests nothing else");
        // 新一场开始（回到准备阶段）次数重置。
        ModeCommand command;
        flow.Update(command, MatchRemote(false), MatchReferee(Stage::Preparing), faulted, true, 0.01);
        Check(flow.Retries() == 0 &&
                  CountRequests(flow, MatchRemote(false), match, faulted, 1000, reset) == kMatchAutoRetries,
              "the retry budget comes back for the next match");
    }
    {
        MatchFlow online;
        Check(CountRequests(online, MatchRemote(true), match, faulted, 1000, reset) == 0,
              "with the remote online the commander resets faults, not the machine");
        for (SafetyFault fault : {SafetyFault::SliderSync, SafetyFault::InvalidInput, SafetyFault::HomeOverrun,
                                  SafetyFault::NoDarts, SafetyFault::NotLatched, SafetyFault::OutOfMatch}) {
            MatchMechanism hard = faulted;
            hard.fault = fault;
            MatchFlow flow;
            Check(CountRequests(flow, MatchRemote(false), match, hard, 1000, reset) == 0,
                  "faults that need a person are never reset automatically");
        }
        MatchMechanism dead = faulted;
        dead.motors_online = false;
        MatchFlow motors;
        Check(CountRequests(motors, MatchRemote(false), match, dead, 1000, reset) == 0,
              "no automatic reset while motors are offline");
        RefereeInput silent = match;
        silent.online = false;
        MatchFlow referee_gone;
        Check(CountRequests(referee_gone, MatchRemote(false), silent, faulted, 1000, reset) == 0,
              "no automatic reset while the referee is offline");
    }
}

// 把 FakeIo、库存、发射流程、模式映射和比赛流程接成一圈，按适配层 Tick 的顺序执行。
struct MatchRig {
    MatchRig() : sequence(io, inventory), mode(true) {
        inventory.ResetManual();
        referee.online = true;
    }
    void Step() {
        io.Advance();
        io.state.remote_online = remote.online;
        io.state.competition = true;
        io.state.referee_online = referee.online;
        io.state.gate_open = referee.gate_open;
        io.state.remote_required = !MatchFlow::RemoteOptional(true, referee);
        io.state.launch_allowed = MatchFlow::LaunchAllowed(true, referee);
        MatchMechanism mechanism;
        mechanism.slider_homed = io.state.slider_homed;
        mechanism.aim_homed = true;
        mechanism.all_homed = io.state.all_homed;
        mechanism.motors_online = io.state.motors_online;
        mechanism.busy = sequence.Busy();
        mechanism.decocking = sequence.Decocking();
        mechanism.cocking = sequence.Cocking();
        mechanism.seated = inventory.Seated();
        mechanism.latch = io.state.latch_state;
        mechanism.fault = sequence.Fault();
        mechanism.darts = inventory.Remaining();
        ModeCommand command = mode.Update(remote, referee, 0.01);
        flow.Update(command, remote, referee, mechanism, true, 0.01);
        if (command.estop) { ++estop_ticks; }
        if ((command.fault_reset || command.auto_reset) && sequence.Fault() != SafetyFault::None) {
            sequence.Reset();
            ++resets;
        }
        if (command.stop_sequence && sequence.Busy()) { sequence.Cancel(); }
        if (sequence.Fault() == SafetyFault::None) {
            if (command.auto_cock && !sequence.Busy()) {
                ++cock_requests;
                sequence.CommandCock();
            }
            if (command.auto_decock && !sequence.Busy()) {
                ++decock_requests;
                sequence.CommandDecock();
            }
            if (command.fire && !sequence.Busy() && io.state.launch_allowed) {
                ++fire_requests;
                sequence.CommandFire();
            }
        }
        if (command.cocked_warning) { ++warnings; }
        if (sequence.Busy()) { sequence.Tick(now, command.mode != Mode::Powerless); }
        now += 0.01;
    }
    void Run(int ticks) {
        for (int tick = 0; tick < ticks; ++tick) { Step(); }
    }
    FakeIo io;
    DartInventory inventory;
    LaunchSequence sequence;
    ModeLogic mode;
    MatchFlow flow;
    RemoteInput remote = MatchRemote(true, Switch::Middle);
    RefereeInput referee;
    double now = 0;
    int cock_requests = 0, decock_requests = 0, fire_requests = 0, resets = 0, warnings = 0, estop_ticks = 0;
};

void TestMatchRig() {
    {
        // 一整场：准备阶段不上膛；开赛自动上膛；闸门没开等着；闸门全开自动发射；没镖了不再上膛。
        MatchRig rig;
        rig.io.state.latch_state = LatchState::Released;
        rig.io.state.slider = kCockPosition;
        rig.referee.stage = Stage::Preparing;
        rig.referee.stage_remaining = 120;
        rig.Run(500);
        Check(rig.cock_requests == 0 && !rig.sequence.Busy() && rig.io.state.latch_state == LatchState::Released,
              "nothing is cocked during preparation");
        rig.referee.stage = Stage::InMatch;
        rig.referee.stage_remaining = 400;
        rig.remote.online = false;
        rig.Run(3000);
        Check(rig.cock_requests == 1 && rig.sequence.Fault() == SafetyFault::None && !rig.sequence.Busy() &&
                  rig.io.state.latch_state == LatchState::Latched && rig.io.unlocks == 0,
              "the match start cocks the launcher once, with the remote offline");
        rig.Run(1000);
        Check(rig.io.unlocks == 0 && rig.fire_requests == 0 && rig.cock_requests == 1,
              "a cocked launcher waits for the gate");
        rig.referee.gate_open = true;
        rig.Run(1500);
        Check(rig.fire_requests == 1 && rig.io.unlocks == 1 && rig.sequence.Fault() == SafetyFault::None &&
                  rig.inventory.Remaining() == 0 && rig.io.state.latch_state == LatchState::Released,
              "the open gate fires exactly one shot");
        rig.Run(3000);
        Check(rig.cock_requests == 1 && rig.fire_requests == 1 && rig.decock_requests == 0,
              "an empty launcher is neither cocked nor decocked again");
    }
    {
        // 快结束：上着膛、闸门没开，自动退膛，不发射。
        MatchRig rig;
        rig.referee.stage = Stage::InMatch;
        rig.referee.stage_remaining = 15;
        rig.remote.online = false;
        rig.Run(3000);
        Check(rig.decock_requests == 1 && rig.io.unlocks == 0 && rig.fire_requests == 0 &&
                  rig.sequence.Fault() == SafetyFault::None && rig.io.state.latch_state == LatchState::Released &&
                  Near(rig.io.state.slider, kSliderPark),
              "a launcher still cocked near the end is decocked without firing");
    }
    {
        // 结算：上着膛，遥控器不在线也退膛，不会因为遥控器离线报故障。
        MatchRig rig;
        rig.referee.stage = Stage::Settlement;
        rig.remote.online = false;
        rig.Run(3000);
        Check(rig.decock_requests == 1 && rig.sequence.Fault() == SafetyFault::None &&
                  rig.io.state.latch_state == LatchState::Released && rig.io.unlocks == 0,
              "settlement decocks a cocked launcher even with the remote offline");
    }
    {
        // 倒计时里发现上着膛：只报警，不动。
        MatchRig rig;
        rig.referee.stage = Stage::Countdown;
        rig.Run(2000);
        Check(rig.decock_requests == 0 && rig.cock_requests == 0 && !rig.sequence.Busy() && rig.warnings > 0 &&
                  rig.io.state.latch_state == LatchState::Latched,
              "a launcher found cocked before the start is only warned about");
    }
    {
        // 遥控器急停：停掉正在跑的上膛流程。
        MatchRig rig;
        rig.io.state.latch_state = LatchState::Released;
        rig.io.state.slider = kCockPosition;
        rig.referee.stage = Stage::InMatch;
        rig.referee.stage_remaining = 400;
        rig.Run(50);
        Check(rig.sequence.Busy() && rig.cock_requests == 1, "the cocking sequence is running");
        rig.remote.right = Switch::Down;
        rig.Run(5);
        Check(!rig.sequence.Busy() && rig.estop_ticks > 0, "the emergency stop cancels the running sequence");
        const int requests = rig.cock_requests;
        rig.Run(500);
        Check(rig.cock_requests == requests && !rig.sequence.Busy(), "nothing restarts while the emergency stop is held");
    }
    {
        // 上膛卡住超时：遥控器不在线时自动复位重试，次数有限；遥控器在线时不自动复位。
        for (bool remote_online : {false, true}) {
            MatchRig rig;
            rig.io.state.latch_state = LatchState::Released;
            rig.io.state.slider = kCockPosition;
            rig.io.press_blocked = true;
            rig.referee.stage = Stage::InMatch;
            rig.referee.stage_remaining = 400;
            rig.remote.online = remote_online;
            rig.Run(6000);
            if (remote_online) {
                Check(rig.resets == 0 && rig.cock_requests == 1 && rig.sequence.Fault() == SafetyFault::Timeout,
                      "with the remote online a stuck cocking stays faulted for the commander to reset");
            } else {
                Check(rig.resets == kMatchAutoRetries && rig.cock_requests == kMatchAutoRetries + 1 &&
                          rig.sequence.Fault() == SafetyFault::Timeout,
                      "with the remote offline a stuck cocking is retried a limited number of times");
            }
        }
    }
}

void TestMatchSafety() {
    Safety safety;
    for (int index = 0; index < 5; ++index) { safety.MotorFeedback(index, 1.0); }
    safety.RemoteFeedback(0.5);
    Check(safety.Check(1.0, false) == SafetyFault::RemoteOffline, "a stale remote faults by default");
    Check(safety.Check(1.0, false, false) == SafetyFault::None, "a stale remote is ignored when it is not required");
    Safety never;
    for (int index = 0; index < 5; ++index) { never.MotorFeedback(index, 1.0); }
    Check(never.Check(1.0, false, false) == SafetyFault::None, "a remote that never connected is ignored when not required");
    Check(never.Check(1.0, false, true) == SafetyFault::RemoteOffline, "a remote that never connected faults when required");

    SafetyState good;
    good.remote_online = true;
    good.motors_online = true;
    good.all_homed = true;
    good.latch_state = LatchState::Latched;
    good.seated = true;
    good.arm = kStandby;
    good.aimed = true;
    good.slider = kSliderPark;
    good.competition = true;
    good.referee_online = true;
    good.gate_open = true;
    Check(Safety::FireBlocker(good) == SafetyFault::None, "a match launch snapshot passes");
    good.remote_online = false;
    Check(Safety::FireBlocker(good) == SafetyFault::RemoteOffline, "an offline remote blocks launch by default");
    good.remote_required = false;
    Check(Safety::FireBlocker(good) == SafetyFault::None, "an offline remote does not block launch when not required");
    good.launch_allowed = false;
    Check(Safety::FireBlocker(good) == SafetyFault::OutOfMatch, "a stage that forbids launching blocks the shot");
    good.referee_online = false;
    Check(Safety::FireBlocker(good) == SafetyFault::RefereeOffline, "an offline referee is reported before the stage");
    good.referee_online = true;
    good.launch_allowed = true;
    good.gate_open = false;
    Check(Safety::FireBlocker(good) == SafetyFault::GateClosed, "a closed gate still blocks launch");
    Check(std::string(Safety::Message(SafetyFault::OutOfMatch)) == "当前比赛阶段不许发射", "the stage fault has a message");

    // 发射流程：阶段不对，CommandFire 直接拒绝。
    FakeIo io;
    io.state.competition = true;
    io.state.referee_online = true;
    io.state.gate_open = true;
    io.state.launch_allowed = false;
    DartInventory inventory;
    inventory.ResetManual();
    LaunchSequence sequence(io, inventory);
    Check(!sequence.CommandFire() && sequence.Fault() == SafetyFault::OutOfMatch, "firing outside the allowed stages is refused");

    // 遥控器不在线、也不要求在线：流程照走；要求在线则报遥控器离线。
    for (bool required : {false, true}) {
        FakeIo remote_io;
        remote_io.state.remote_online = false;
        remote_io.state.remote_required = required;
        DartInventory remote_inventory;
        LaunchSequence decock(remote_io, remote_inventory);
        Check(decock.CommandDecock(), "decock is accepted with the remote offline");
        RunSequence(decock, remote_io);
        if (required) {
            Check(decock.Fault() == SafetyFault::RemoteOffline, "a required remote that is offline fails the sequence");
        } else {
            Check(decock.Fault() == SafetyFault::None && remote_io.state.latch_state == LatchState::Released,
                  "a sequence runs to the end with the remote offline when it is not required");
        }
    }

    // Decocking 只在退膛流程里为真，取消、完成、故障以后都清掉。
    FakeIo flag_io;
    DartInventory flag_inventory;
    LaunchSequence flag(flag_io, flag_inventory);
    Check(!flag.Decocking(), "an idle sequence is not decocking");
    Check(flag.CommandDecock() && flag.Decocking(), "a decock command marks the sequence as decocking");
    flag.Cancel();
    Check(!flag.Decocking(), "cancelling clears the decocking mark");
    Check(flag.CommandDecock(), "decock is accepted again");
    RunSequence(flag, flag_io);
    Check(!flag.Decocking() && !flag.Busy(), "a finished decock is no longer decocking");
    FakeIo cock_io;
    cock_io.state.latch_state = LatchState::Released;
    cock_io.state.slider = kCockPosition;
    DartInventory cock_inventory;
    LaunchSequence cock(cock_io, cock_inventory);
    Check(cock.CommandCock() && !cock.Decocking(), "a cock command is not a decock");
    RunSequence(cock, cock_io);
    Check(!cock.Decocking() && cock_io.state.latch_state == LatchState::Latched, "cocking never reports decocking");
}

void TestRefereeTracker() {
    RefereeInput out;
    RefereeTracker tracker;
    RefereeRaw raw; // 模块里还什么都没收到：全是初始值 0
    tracker.Update(raw, 0.5, out);
    Check(!out.gate_open && out.stage == Stage::Unknown && out.stage_remaining == 0 && !out.dart_valid &&
              out.launch_time == 0,
          "nothing received yet: the zero gate status must not read as open");
    // 0x0001 先到，0x020A 还没到：阶段有效，闸门仍不算开，因为初始值 0 就是“已开启”。
    raw.gs_seq = 1;
    raw.game_progress = 4;
    raw.stage_remain_time = 380;
    tracker.Update(raw, 1.0, out);
    Check(out.stage == Stage::InMatch && out.stage_remaining == 380 && !out.gate_open,
          "the stage is valid before any 0x020A and the gate still does not read as open");
    // 0x020A 到了，状态 0：全开；超过 2 s 没新帧就不算。
    raw.dc_seq = 1;
    raw.opening_status = 0;
    tracker.Update(raw, 1.0, out);
    Check(out.gate_open, "a received 0x020A with status 0 is an open gate");
    tracker.Update(raw, 1.0 + kRefereeGateStale, out);
    Check(out.gate_open, "the gate stays open exactly up to the stale limit");
    tracker.Update(raw, 1.0 + kRefereeGateStale + 0.01, out);
    Check(!out.gate_open, "a gate not refreshed for more than the stale limit is not open");
    raw.dc_seq = 2;
    tracker.Update(raw, 10.0, out);
    Check(out.gate_open, "a new frame refreshes the gate");
    // 状态 1（关闭）、2（正在开关）都不算开；发射指令时间照传。
    for (int status : {1, 2}) {
        raw.dc_seq = static_cast<std::uint8_t>(raw.dc_seq + 1);
        raw.opening_status = static_cast<std::uint8_t>(status);
        raw.launch_time = 123;
        tracker.Update(raw, 10.0, out);
        Check(!out.gate_open && out.launch_time == 123,
              "a closed or moving gate is not open and the launch time passes through");
    }
    // 序号回绕（255 到 0）也是新帧。
    RefereeTracker wrap;
    raw = RefereeRaw{};
    raw.dc_seq = 255;
    wrap.Update(raw, 1.0, out);
    Check(out.gate_open, "sequence 255 counts as received");
    raw.dc_seq = 0;
    wrap.Update(raw, 10.0, out);
    Check(out.gate_open, "a sequence that wraps to 0 is a new frame");
    // 比赛阶段：超过 5 s 没新帧就是未知，0~5 以外也是未知。
    RefereeTracker stage;
    raw = RefereeRaw{};
    raw.gs_seq = 7;
    raw.game_progress = 5;
    raw.stage_remain_time = 40;
    stage.Update(raw, 100.0, out);
    Check(out.stage == Stage::Settlement && out.stage_remaining == 40, "settlement maps from 5");
    stage.Update(raw, 100.0 + kRefereeStageStale, out);
    Check(out.stage == Stage::Settlement, "the stage stays valid up to the stale limit");
    stage.Update(raw, 100.0 + kRefereeStageStale + 0.01, out);
    Check(out.stage == Stage::Unknown && out.stage_remaining == 0, "a stage not refreshed for too long is unknown");
    for (int progress : {6, 9, 15}) {
        raw.gs_seq = static_cast<std::uint8_t>(raw.gs_seq + 1);
        raw.game_progress = static_cast<std::uint8_t>(progress);
        stage.Update(raw, 200.0, out);
        Check(out.stage == Stage::Unknown, "a stage code outside 0..5 is unknown");
    }
    for (int progress = 0; progress <= 5; ++progress) {
        raw.gs_seq = static_cast<std::uint8_t>(raw.gs_seq + 1);
        raw.game_progress = static_cast<std::uint8_t>(progress);
        stage.Update(raw, 201.0, out);
        Check(static_cast<int>(out.stage) == progress, "stage numbers follow the protocol");
    }
    // 0x0105：显示用，同样靠序号和新旧。
    RefereeTracker dart;
    raw = RefereeRaw{};
    dart.Update(raw, 1.0, out);
    Check(!out.dart_valid && out.dart_target == 0, "0x0105 is not valid before it is received");
    raw.dart_seq = 1;
    raw.dart_countdown = 30;
    raw.dart_target = 4;
    raw.dart_last_target = 6;
    raw.dart_hits = 4;
    dart.Update(raw, 2.0, out);
    Check(out.dart_valid && out.dart_countdown == 30 && out.dart_target == 4 && out.dart_last_target == 6 &&
              out.dart_hits == 4,
          "0x0105 fields pass through, including the terminal moving target 4");
    dart.Update(raw, 2.0 + kRefereeStageStale + 0.01, out);
    Check(!out.dart_valid && out.dart_countdown == 0 && out.dart_target == 0, "stale 0x0105 data is dropped");
}

// 独立审查（2026-10-31）指出的问题，每条一个回归检查。
void TestMatchReviewFixes() {
    MatchMechanism cocked = ReadyMechanism();
    cocked.latch = LatchState::Latched;
    const RefereeInput match = MatchReferee(Stage::InMatch, 300);
    RefereeInput offline_referee = match;
    offline_referee.online = false; // 裁判系统掉线
    RefereeInput stale_stage = match;
    stale_stage.stage = Stage::Unknown; // 在线，但 0x0001 太久没更新

    // 1. 急停锁存不能被裁判系统掉线、阶段变未知清掉。
    for (const RefereeInput &gap : {offline_referee, stale_stage}) {
        MatchFlow flow;
        ModeLogic mode(true);
        MatchTick(flow, mode, MatchRemote(true, Switch::Middle), match, cocked);
        Check(MatchTick(flow, mode, MatchRemote(true, Switch::Down), match, cocked).estop,
              "moving the switch down during the match latches the emergency stop");
        for (int tick = 0; tick < 20; ++tick) {
            MatchTick(flow, mode, MatchRemote(true, Switch::Down), gap, cocked);
        }
        ModeCommand command = MatchTick(flow, mode, MatchRemote(true, Switch::Down), match, cocked);
        Check(command.estop && command.mode == Mode::Powerless && flow.EmergencyStop() && command.stop_sequence,
              "an emergency stop survives the referee dropping out and coming back with the switch still down");
        for (int tick = 0; tick < 110; ++tick) {
            MatchTick(flow, mode, MatchRemote(true, Switch::Down), match, cocked);
        }
        command = MatchTick(flow, mode, MatchRemote(true, Switch::Middle), match, cocked);
        Check(command.fault_reset && !command.estop && command.mode == Mode::Automatic,
              "the reset gesture clears an emergency stop that lived through a referee dropout");
    }
    {
        // 阶段未知时拨到下，也要记下来。
        MatchFlow flow;
        ModeLogic mode(true);
        MatchTick(flow, mode, MatchRemote(true, Switch::Middle), match, cocked);
        MatchTick(flow, mode, MatchRemote(true, Switch::Middle), offline_referee, cocked);
        MatchTick(flow, mode, MatchRemote(true, Switch::Down), offline_referee, cocked);
        const ModeCommand command = MatchTick(flow, mode, MatchRemote(true, Switch::Down), match, cocked);
        Check(command.estop && command.mode == Mode::Powerless,
              "a switch moved down while the stage was unknown still counts once the match is back");
    }
    {
        // 下一场开始（准备阶段）才清掉；新一场开赛时拨杆一直在下不算急停。
        MatchFlow flow;
        ModeLogic mode(true);
        MatchTick(flow, mode, MatchRemote(true, Switch::Middle), match, cocked);
        Check(MatchTick(flow, mode, MatchRemote(true, Switch::Down), match, cocked).estop, "emergency stop latched");
        ModeCommand command = MatchTick(flow, mode, MatchRemote(true, Switch::Down), MatchReferee(Stage::Preparing), cocked);
        Check(!command.estop && !flow.EmergencyStop(), "the next match starts without the emergency stop");
        command = MatchTick(flow, mode, MatchRemote(true, Switch::Down), match, cocked);
        Check(!command.estop && command.mode == Mode::Automatic,
              "a switch left down into the next match is not an emergency stop");
    }

    // 2. 遥控器断线重连：拨杆还在下不算急停；断线期间拨到了下才算。
    {
        MatchFlow flow;
        ModeLogic mode(true);
        MatchTick(flow, mode, MatchRemote(true, Switch::Down), MatchReferee(Stage::Countdown), cocked);
        MatchTick(flow, mode, MatchRemote(true, Switch::Down), match, cocked);
        for (int tick = 0; tick < 15; ++tick) {
            MatchTick(flow, mode, MatchRemote(false, Switch::Down), match, cocked);
        }
        const ModeCommand command = MatchTick(flow, mode, MatchRemote(true, Switch::Down), match, cocked);
        Check(!command.estop && command.mode == Mode::Automatic,
              "a remote that drops and returns with the switch still down is not an emergency stop");
    }
    {
        MatchFlow flow;
        ModeLogic mode(true);
        MatchTick(flow, mode, MatchRemote(true, Switch::Middle), match, cocked);
        for (int tick = 0; tick < 15; ++tick) {
            MatchTick(flow, mode, MatchRemote(false, Switch::Middle), match, cocked);
        }
        const ModeCommand command = MatchTick(flow, mode, MatchRemote(true, Switch::Down), match, cocked);
        Check(command.estop, "a switch that was moved down while the remote was offline is an emergency stop");
    }

    // 3. 结算时正在跑的上膛不取消，做完再退膛；退膛前轴没回零先回零。
    {
        MatchFlow flow;
        MatchMechanism cocking = ReadyMechanism();
        cocking.busy = true;
        cocking.cocking = true;
        ModeCommand command;
        command.stop_sequence = true; // 遥控器不在线时 ModeLogic 会这样要求
        flow.Update(command, MatchRemote(false), MatchReferee(Stage::Settlement), cocking, true, 0.01);
        Check(command.match_override && !command.stop_sequence && !command.auto_decock,
              "a cock still running at settlement is left to finish");
        ModeCommand next;
        flow.Update(next, MatchRemote(false), MatchReferee(Stage::Settlement), cocked, true, 0.01);
        Check(next.auto_decock, "once the cock finished at settlement the launcher is decocked");
    }
    {
        MatchFlow flow;
        MatchMechanism lost = cocked;
        lost.slider_homed = false;
        lost.all_homed = false;
        ModeCommand command;
        flow.Update(command, MatchRemote(false), MatchReferee(Stage::Settlement), lost, true, 0.01);
        Check(command.auto_home_slider && !command.auto_home_aim && !command.auto_decock,
              "settlement homes a lost axis before decocking");
    }

    // 4. leave_manual 只在接管的第一拍发；ModeLogic 自己的不能带进来，否则会打断自动回零。
    {
        MatchFlow flow;
        ModeLogic mode(true);
        Check(MatchTick(flow, mode, MatchRemote(true, Switch::Middle), match, cocked).leave_manual,
              "the first taken-over tick stops the manual jogs");
        Check(!MatchTick(flow, mode, MatchRemote(false, Switch::Middle), match, cocked).leave_manual,
              "the remote dropping out of manual mode does not send leave_manual again");
    }
    {
        MatchFlow flow;
        ModeLogic mode(true);
        MatchTick(flow, mode, MatchRemote(true, Switch::Middle), match, cocked);
        MatchTick(flow, mode, MatchRemote(true, Switch::Middle), match, cocked);
        Check(!MatchTick(flow, mode, MatchRemote(true, Switch::Up), match, cocked).leave_manual,
              "switching the remote from manual to automatic does not send leave_manual again");
    }

    // 5. 发射流程自己也拒绝在不许上膛的阶段开始上膛。
    {
        FakeIo io;
        io.state.latch_state = LatchState::Released;
        io.state.slider = kCockPosition;
        io.state.launch_allowed = false;
        DartInventory inventory;
        LaunchSequence sequence(io, inventory);
        Check(!sequence.CommandCock() && !sequence.CommandSalvo(1) && !sequence.CommandLoad() && !sequence.Busy() &&
                  sequence.Fault() == SafetyFault::None && !sequence.Cocking(),
              "the sequence refuses to start cocking, salvo or load where launching is not allowed");
        io.state.launch_allowed = true;
        Check(sequence.CommandCock() && sequence.Cocking() && !sequence.Decocking(),
              "an allowed cock command marks the sequence as cocking");
        sequence.Cancel();
        Check(!sequence.Cocking(), "cancelling clears the cocking mark");
        Check(sequence.CommandCock(), "cock is accepted again");
        RunSequence(sequence, io);
        Check(!sequence.Cocking() && !sequence.Busy() && io.state.latch_state == LatchState::Latched,
              "a finished cock is no longer cocking");
    }

    // 6. 整圈：结算时上膛还在跑，做完以后自动退膛，不发射。
    {
        MatchRig rig;
        rig.io.state.latch_state = LatchState::Released;
        rig.io.state.slider = kCockPosition;
        rig.referee.stage = Stage::InMatch;
        rig.referee.stage_remaining = 60;
        rig.remote.online = false;
        rig.Run(50);
        Check(rig.sequence.Cocking(), "the cocking sequence is running");
        rig.referee.stage = Stage::Settlement;
        rig.referee.stage_remaining = 30;
        rig.Run(4000);
        Check(!rig.sequence.Busy() && rig.sequence.Fault() == SafetyFault::None && rig.decock_requests == 1 &&
                  rig.io.unlocks == 0 && rig.io.state.latch_state == LatchState::Released &&
                  Near(rig.io.state.slider, kSliderPark),
              "a cock still running when settlement starts finishes and is then decocked, without firing");
    }
}

void TestDelayedPrefetchRegression() {
    for (int side : {-1, 1}) {
        FakeIo io;
        DartInventory inventory;
        if (side < 0) {
            inventory.ResetSeatedLeft();
        } else {
            inventory.ResetFull();
            Check(inventory.Fire() && inventory.Release(), "right prefetch starts with an empty magnet");
        }
        LaunchSequence sequence(io, inventory);
        Check(sequence.CommandSalvo(2), "delayed prefetch starts");
        bool lowered = false, lifted_after_shot = false;
        for (int tick = 0; tick < 20000 && sequence.Busy(); ++tick) {
            io.Advance();
            sequence.Tick(tick * 0.01);
            if (std::string(sequence.StepName()) == "取镖：下探") { lowered = true; }
            if (lowered && sequence.Shots() == 0) {
                Check(Near(io.crank_target, side < 0 ? kCrankFetchLeft : kCrankFetchRight) &&
                          Near(io.arm_target, side < 0 ? kFetchLeft : kFetchRight),
                      "prefetched dart stays supported until the first flight completes");
            }
            if (lowered && sequence.Shots() > 0 && Near(io.crank_target, kCrankRetracted) &&
                !io.crank_speed_log.empty() && Near(io.crank_speed_log.back(), kCrankLiftSpeed)) {
                lifted_after_shot = true;
            }
        }
        Check(lifted_after_shot && !sequence.Busy() && sequence.Fault() == SafetyFault::None &&
                  sequence.Shots() == 2 && io.unlocks == 2 && inventory.Remaining() == (side < 0 ? 0 : 1),
              "one start lifts after flight and automatically fires both darts");
    }
}

void TestPrefetchInterruption() {
    for (int side : {-1, 1}) {
        for (int phase = 0; phase < 3; ++phase) {
            for (int interruption = 0; interruption < 3; ++interruption) {
                FakeIo io;
                DartInventory inventory;
                if (side < 0) {
                    inventory.ResetSeatedLeft();
                } else {
                    inventory.ResetFull();
                    Check(inventory.Fire() && inventory.Release(), "right interruption starts with an empty magnet");
                }
                if (phase == 0) { io.state.aimed = false; }
                LaunchSequence sequence(io, inventory);
                Check(sequence.CommandSalvo(2), "prefetch interruption starts");
                double now = 0;
                bool reached = false;
                for (int tick = 0; tick < 20000 && sequence.Busy(); ++tick) {
                    now = tick * 0.01;
                    io.Advance();
                    sequence.Tick(now);
                    const std::string step = sequence.StepName();
                    reached = phase == 0 ? step == "瞄准：等 yaw / pitch 到位" :
                        phase == 1 ? step == "飞行" : step == "取镖：抬起";
                    if (reached) { break; }
                }
                Check(reached && inventory.Held() && inventory.HeldSide() == side,
                      "interruption reaches its selected prefetch phase with its source");
                const int shots = sequence.Shots(), unlocks = io.unlocks;
                if (interruption == 0) {
                    sequence.Cancel();
                } else if (interruption == 1) {
                    io.state.fault = SafetyFault::MotorOffline;
                    sequence.Tick(now + 0.01);
                } else {
                    sequence.Tick(now + 0.01, false);
                }
                const double held_crank = io.state.crank;
                Check(!sequence.Busy() && inventory.Held() && inventory.HeldSide() == side &&
                          Near(io.crank_target, held_crank),
                      "interruption keeps the source and stops the crank at its current command");
                io.state.fault = SafetyFault::None;
                for (int tick = 0; tick < 10; ++tick) {
                    io.Advance();
                    sequence.Tick(now + 0.02 + tick * 0.01);
                }
                Check(!sequence.Busy() && sequence.Shots() == shots && io.unlocks == unlocks &&
                          Near(io.state.crank, held_crank),
                      "power or feedback recovery cannot lift or fire without a new request");
                if (interruption == 1) { sequence.Reset(); }
                io.state.aimed = true;
                const std::size_t commands = io.crank_log.size();
                Check(sequence.CommandSalvo(1), "an explicit request restarts interrupted prefetch");
                for (int tick = 0; tick < 20000 && sequence.Busy() && io.crank_log.size() == commands; ++tick) {
                    io.Advance();
                    sequence.Tick(now + 0.13 + tick * 0.01);
                }
                Check(io.crank_log.size() > commands && Near(io.crank_log[commands], kCrankRetracted) &&
                          Near(io.crank_speed_log[commands], kCrankLiftSpeed) && io.unlocks == unlocks &&
                          inventory.Held() && inventory.HeldSide() == side,
                      "restarting first lifts the retained dart under control without firing or re-gripping");
            }
        }
    }
}

void TestSingleShotPrefetchCompletion() {
    for (bool holder : {false, true}) {
        FakeIo io;
        DartInventory inventory;
        if (holder) { inventory.ResetSeatedLeft(); } else { inventory.ResetManual(); }
        LaunchSequence sequence(io, inventory);
        Check(sequence.CommandSalvo(1), "single shot starts");
        RunSequence(sequence, io);
        Check(!sequence.Busy() && sequence.Fault() == SafetyFault::None && sequence.Shots() == 1,
              "single shot completes after its optional prefetch");
        if (holder) {
            Check(inventory.Held() && inventory.HeldSide() == -1 && Near(io.state.crank, 0) &&
                      Near(io.state.arm, -kStandby),
                  "single shot lifts and parks its prefetched dart after flight");
        } else {
            Check(!inventory.Held() && io.crank_log.empty() && io.arm_log.empty(),
                  "single shot without a holder adds no fetch motion");
        }
    }
}

void TestTensionModbus() {
    const std::uint8_t vector[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    Check(ModbusCrc16(vector, sizeof(vector)) == 0x4B37, "tension CRC standard vector");
    Check(ModbusCrc16(nullptr, 0) == 0xFFFF && ModbusCrc16(vector, 0) == 0xFFFF,
          "tension CRC empty inputs");

    Check(BuildTensionReadRequest(kTensionRightAddr) ==
              std::array<std::uint8_t, kTensionRequestSize>{0x01, 0x03, 0x00, 0x02, 0x00, 0x02, 0x65, 0xCB},
          "tension right request frame");
    Check(BuildTensionReadRequest(kTensionLeftAddr) ==
              std::array<std::uint8_t, kTensionRequestSize>{0x02, 0x03, 0x00, 0x02, 0x00, 0x02, 0x65, 0xF8},
          "tension left request frame");

    auto response = [](std::uint8_t addr, std::uint16_t sign, std::uint16_t magnitude) {
        std::array<std::uint8_t, kTensionResponseSize> frame{
            addr, kTensionFuncRead, kTensionResponseDataBytes,
            static_cast<std::uint8_t>(sign >> 8U), static_cast<std::uint8_t>(sign),
            static_cast<std::uint8_t>(magnitude >> 8U), static_cast<std::uint8_t>(magnitude), 0, 0};
        const std::uint16_t crc = ModbusCrc16(frame.data(), 7);
        frame[7] = static_cast<std::uint8_t>(crc);
        frame[8] = static_cast<std::uint8_t>(crc >> 8U);
        return frame;
    };
    auto exception = [](std::uint8_t addr, std::uint8_t code) {
        std::array<std::uint8_t, kTensionExceptionSize> frame{addr, kTensionFuncException, code, 0, 0};
        const std::uint16_t crc = ModbusCrc16(frame.data(), 3);
        frame[3] = static_cast<std::uint8_t>(crc);
        frame[4] = static_cast<std::uint8_t>(crc >> 8U);
        return frame;
    };
    auto check_value = [](const std::array<std::uint8_t, kTensionResponseSize> &frame,
                          std::uint8_t addr, std::int32_t expected, const char *label) {
        std::int32_t value = 0;
        Check(ParseTensionResponse(frame.data(), frame.size(), addr, value) == ModbusParseStatus::Ok &&
                  value == expected, label);
    };

    check_value(response(1, 0, 1000), 1, 1000, "tension right positive response");
    check_value(response(2, 1, 500), 2, -500, "tension left negative response");
    check_value(response(1, 0, 0), 1, 0, "tension positive zero response");
    check_value(response(2, 1, 0), 2, 0, "tension negative zero response");
    check_value(response(1, 0, 65000), 1, 65000, "tension positive full scale");
    check_value(response(2, 1, 65535), 2, -65535, "tension negative full scale");

    for (std::uint8_t addr : {kTensionRightAddr, kTensionLeftAddr}) {
        const auto frame = exception(addr, 2);
        std::int32_t value = 123456;
        Check(ParseTensionResponse(frame.data(), frame.size(), addr, value) == ModbusParseStatus::Exception &&
                  value == 123456, "tension exception response preserves value");
    }

    // 5c Stage 1: generic 0x03 read, 0x06 write + echo, and special baud frame
    Check(TensionBaudRateFromCode(1) == 9600 && TensionBaudRateFromCode(5) == 115200 &&
              TensionBaudRateFromCode(6) == 0, "tension baud code table");
    Check(BuildModbusReadRegs(kTensionRightAddr, kTensionRegStart, kTensionRegCount) ==
              BuildTensionReadRequest(kTensionRightAddr), "generic 0x03 matches tension read");

    const auto wframe = BuildModbusWriteSingleReg(2, kTensionRegAdSpeed, 2);
    Check(wframe[0] == 2 && wframe[1] == 0x06 && wframe[2] == 0x00 && wframe[3] == 0x07 &&
              wframe[4] == 0x00 && wframe[5] == 0x02, "modbus 0x06 write frame bytes");
    Check(ParseModbusWriteSingleEcho(wframe.data(), wframe.size(), 2, kTensionRegAdSpeed, 2) ==
              ModbusParseStatus::Ok, "modbus 0x06 echo ok");
    Check(ParseModbusWriteSingleEcho(wframe.data(), wframe.size(), 1, kTensionRegAdSpeed, 2) ==
              ModbusParseStatus::Invalid, "modbus 0x06 echo rejects wrong addr");

    std::array<std::uint8_t, 17> r6{1, 3, 12, 0, 1, 0, 2, 0, 0, 0, 1, 0, 5, 0, 0, 0, 0};
    const std::uint16_t rcrc = ModbusCrc16(r6.data(), 15);
    r6[15] = static_cast<std::uint8_t>(rcrc);
    r6[16] = static_cast<std::uint8_t>(rcrc >> 8U);
    std::array<std::uint16_t, 6> regs{};
    Check(ParseModbusReadRegs(r6.data(), r6.size(), 1, regs.data(), regs.size()) == ModbusParseStatus::Ok &&
              regs[0] == 1 && regs[1] == 2 && regs[2] == 0 && regs[3] == 1 && regs[4] == 5 && regs[5] == 0,
          "parse 6 modbus regs 06..11");
    const auto exc6 = exception(1, 3);
    Check(ParseModbusReadRegs(exc6.data(), exc6.size(), 1, regs.data(), regs.size()) ==
              ModbusParseStatus::Exception, "parse modbus regs exception");

    Check(BuildSpecialSetBaud(5) == std::array<std::uint8_t, 5>{0xC4, 0x3B, 0xA9, 0x56, 0x05},
          "special set baud 115200 frame");
    Check(BuildSpecialSetBaud(6) == std::array<std::uint8_t, 5>{0, 0, 0, 0, 0},
          "special set baud rejects invalid code > 5");

    const auto valid = response(1, 0, 1000);
    const auto error = exception(1, 2);
    for (std::size_t length = 0; length <= 1; ++length) {
        std::int32_t value = 123456;
        Check(ParseTensionResponse(nullptr, length, 1, value) == ModbusParseStatus::Incomplete &&
                  value == 123456, "tension null short frame is incomplete");
    }
    for (std::size_t length = 2; length < kTensionResponseSize; ++length) {
        std::int32_t value = 123456;
        Check(ParseTensionResponse(valid.data(), length, 1, value) == ModbusParseStatus::Incomplete &&
                  value == 123456, "tension response prefix is incomplete");
    }
    for (std::size_t length = 2; length < kTensionExceptionSize; ++length) {
        std::int32_t value = 123456;
        Check(ParseTensionResponse(error.data(), length, 1, value) == ModbusParseStatus::Incomplete &&
                  value == 123456, "tension exception prefix is incomplete");
    }

    auto damaged = valid;
    damaged[7] ^= 1;
    std::int32_t value = 123456;
    Check(ParseTensionResponse(damaged.data(), damaged.size(), 1, value) == ModbusParseStatus::Invalid &&
              value == 123456, "tension response CRC error");
    auto damaged_exception = error;
    damaged_exception[3] ^= 1;
    Check(ParseTensionResponse(damaged_exception.data(), damaged_exception.size(), 1, value) ==
              ModbusParseStatus::Invalid && value == 123456, "tension exception CRC error");
    Check(ParseTensionResponse(valid.data(), valid.size(), 2, value) == ModbusParseStatus::Invalid &&
              value == 123456, "tension address mismatch");
    auto bad_function = valid;
    bad_function[1] = 0x06;
    Check(ParseTensionResponse(bad_function.data(), bad_function.size(), 1, value) == ModbusParseStatus::Invalid &&
              value == 123456, "tension invalid function");
    auto bad_bytes = valid;
    bad_bytes[2] = 2;
    Check(ParseTensionResponse(bad_bytes.data(), bad_bytes.size(), 1, value) == ModbusParseStatus::Invalid &&
              value == 123456, "tension invalid byte count");
    auto bad_sign = response(1, 2, 1000);
    Check(ParseTensionResponse(bad_sign.data(), bad_sign.size(), 1, value) == ModbusParseStatus::Invalid &&
              value == 123456, "tension invalid sign register");
}

void TestAutomaticHomeStartRegression() {
    auto update_tick = [](MatchFlow &flow, ModeLogic &mode, const RemoteInput &remote,
                          const RefereeInput &referee, const MatchMechanism &mechanism,
                          bool competition) {
        ModeCommand command = mode.Update(remote, referee, 0.01);
        flow.Update(command, remote, referee, mechanism, competition, 0.01);
        return command;
    };

    // 1. 全未回零完整串联（!competition 与 competition && Stage::NotStarted）
    for (bool competition : {false, true}) {
        const RefereeInput referee = competition ? MatchReferee(Stage::NotStarted) : RefereeInput{};
        ModeLogic mode;
        MatchFlow flow;
        RemoteInput remote;
        remote.online = true;
        remote.right = Switch::Up;
        remote.left = Switch::Middle;
        MatchMechanism mechanism;
        mechanism.motors_online = true;

        ModeCommand idle = update_tick(flow, mode, remote, referee, mechanism, competition);
        Check(!idle.auto_home_aim && !idle.auto_home_slider && !idle.salvo && !idle.auto_home_cancel,
              "automatic idle does not start homing before a salvo edge");

        remote.left = Switch::Down;
        ModeCommand start = update_tick(flow, mode, remote, referee, mechanism, competition);
        Check(start.auto_home_aim && !start.auto_home_slider && !start.salvo && !start.auto_home_cancel,
              "automatic start with both axes unhomed requests aim homing and consumes salvo");

        mechanism.homing = true;
        ModeCommand aim_seeking = update_tick(flow, mode, remote, referee, mechanism, competition);
        Check(!aim_seeking.auto_home_aim && !aim_seeking.auto_home_slider && !aim_seeking.salvo &&
                  !aim_seeking.auto_home_cancel,
              "aim seeking does not re-send aim home or start slider home");

        mechanism.aim_homed = true;
        mechanism.homing = true;
        ModeCommand aim_retreating = update_tick(flow, mode, remote, referee, mechanism, competition);
        Check(!aim_retreating.auto_home_aim && !aim_retreating.auto_home_slider && !aim_retreating.salvo &&
                  !aim_retreating.auto_home_cancel,
              "aim retreat with aim_homed=true and homing=true still waits before starting slider");

        mechanism.homing = false;
        ModeCommand slider_start = update_tick(flow, mode, remote, referee, mechanism, competition);
        Check(!slider_start.auto_home_aim && slider_start.auto_home_slider && !slider_start.salvo &&
                  !slider_start.auto_home_cancel,
              "once aim homing finishes, slider homing is requested");

        mechanism.homing = true;
        ModeCommand slider_seeking = update_tick(flow, mode, remote, referee, mechanism, competition);
        Check(!slider_seeking.auto_home_aim && !slider_seeking.auto_home_slider && !slider_seeking.salvo &&
                  !slider_seeking.auto_home_cancel,
              "slider seeking does not re-send slider home");

        mechanism.slider_homed = true;
        mechanism.homing = true;
        ModeCommand slider_retreating = update_tick(flow, mode, remote, referee, mechanism, competition);
        Check(!slider_retreating.auto_home_aim && !slider_retreating.auto_home_slider &&
                  !slider_retreating.salvo && !slider_retreating.auto_home_cancel,
              "slider retreat waits before issuing salvo");

        mechanism.homing = false;
        mechanism.all_homed = false;
        ModeCommand not_all_homed = update_tick(flow, mode, remote, referee, mechanism, competition);
        Check(!not_all_homed.auto_home_aim && !not_all_homed.auto_home_slider && !not_all_homed.salvo &&
                  !not_all_homed.auto_home_cancel,
              "both axes homed with all_homed=false keeps waiting without firing");

        mechanism.all_homed = true;
        ModeCommand launch = update_tick(flow, mode, remote, referee, mechanism, competition);
        Check(launch.salvo && !launch.auto_home_aim && !launch.auto_home_slider &&
                  !launch.auto_home_cancel,
              "all_homed and !homing emits salvo once");

        ModeCommand after = update_tick(flow, mode, remote, referee, mechanism, competition);
        Check(!after.salvo && !after.auto_home_aim && !after.auto_home_slider && !after.auto_home_cancel,
              "salvo is emitted only once after auto-home completes");
    }

    // 2. 部分未回零
    {
        // 仅瞄准未回零：完成后直接发 salvo，不发 slider
        ModeLogic mode;
        MatchFlow flow;
        RemoteInput remote;
        remote.online = true;
        remote.right = Switch::Up;
        remote.left = Switch::Middle;
        RefereeInput referee;
        MatchMechanism mechanism;
        mechanism.motors_online = true;
        mechanism.slider_homed = true;
        update_tick(flow, mode, remote, referee, mechanism, false);

        remote.left = Switch::Down;
        ModeCommand start = update_tick(flow, mode, remote, referee, mechanism, false);
        Check(start.auto_home_aim && !start.auto_home_slider && !start.salvo,
              "aim-only unhomed requests aim home without slider home");

        mechanism.aim_homed = true;
        mechanism.all_homed = true;
        ModeCommand done = update_tick(flow, mode, remote, referee, mechanism, false);
        Check(done.salvo && !done.auto_home_slider && !done.auto_home_aim,
              "aim-only auto-home emits salvo directly once aim finishes");
    }
    {
        // 仅滑块未回零：直接发 auto_home_slider，不发 aim，完成后发 salvo
        ModeLogic mode;
        MatchFlow flow;
        RemoteInput remote;
        remote.online = true;
        remote.right = Switch::Up;
        remote.left = Switch::Middle;
        RefereeInput referee;
        MatchMechanism mechanism;
        mechanism.motors_online = true;
        mechanism.aim_homed = true;
        update_tick(flow, mode, remote, referee, mechanism, false);

        remote.left = Switch::Down;
        ModeCommand start = update_tick(flow, mode, remote, referee, mechanism, false);
        Check(!start.auto_home_aim && start.auto_home_slider && !start.salvo,
              "slider-only unhomed requests slider home directly without aim home");

        mechanism.slider_homed = true;
        mechanism.all_homed = true;
        ModeCommand done = update_tick(flow, mode, remote, referee, mechanism, false);
        Check(done.salvo && !done.auto_home_slider && !done.auto_home_aim,
              "slider-only auto-home emits salvo once slider finishes");
    }

    // 3. 已全部回零直通 & 退让中等待 & 非本流程回零取消不发 auto_home_cancel
    {
        ModeLogic mode;
        MatchFlow flow;
        RemoteInput remote;
        remote.online = true;
        remote.right = Switch::Up;
        remote.left = Switch::Middle;
        RefereeInput referee;
        MatchMechanism mechanism = ReadyMechanism();
        update_tick(flow, mode, remote, referee, mechanism, false);

        remote.left = Switch::Down;
        ModeCommand direct = update_tick(flow, mode, remote, referee, mechanism, false);
        Check(direct.salvo && !direct.auto_home_aim && !direct.auto_home_slider &&
                  !direct.auto_home_cancel,
              "already homed and idle passes salvo through on the same tick");
    }
    {
        ModeLogic mode;
        MatchFlow flow;
        RemoteInput remote;
        remote.online = true;
        remote.right = Switch::Up;
        remote.left = Switch::Middle;
        RefereeInput referee;
        MatchMechanism mechanism = ReadyMechanism();
        mechanism.homing = true;
        update_tick(flow, mode, remote, referee, mechanism, false);

        remote.left = Switch::Down;
        ModeCommand wait = update_tick(flow, mode, remote, referee, mechanism, false);
        Check(!wait.salvo && !wait.auto_home_aim && !wait.auto_home_slider && !wait.auto_home_cancel,
              "all_homed while retreating consumes salvo without re-issuing StartHome");

        mechanism.homing = false;
        ModeCommand launch = update_tick(flow, mode, remote, referee, mechanism, false);
        Check(launch.salvo && !launch.auto_home_aim && !launch.auto_home_slider,
              "once retreat completes, the waiting salvo is emitted");
        ModeCommand after = update_tick(flow, mode, remote, referee, mechanism, false);
        Check(!after.salvo, "retreat-waiting salvo is emitted only once");
    }
    {
        // 非本流程启动的回零期间从 Pending 直接切 Manual / Powerless 时 auto_home_cancel 保持 false 且恢复后不补发 salvo
        for (Switch cancel_right : {Switch::Middle, Switch::Down}) {
            ModeLogic mode;
            MatchFlow flow;
            RemoteInput remote;
            remote.online = true;
            remote.right = Switch::Up;
            remote.left = Switch::Middle;
            RefereeInput referee;
            MatchMechanism mechanism;
            mechanism.motors_online = true;
            mechanism.homing = true;
            update_tick(flow, mode, remote, referee, mechanism, false);

            remote.left = Switch::Down;
            ModeCommand pending = update_tick(flow, mode, remote, referee, mechanism, false);
            Check(!pending.salvo && !pending.auto_home_aim && !pending.auto_home_slider &&
                      !pending.auto_home_cancel,
                  "salvo during externally started homing enters Pending without issuing StartHome");

            remote.right = cancel_right;
            ModeCommand cancelled = update_tick(flow, mode, remote, referee, mechanism, false);
            Check(!cancelled.auto_home_cancel && !cancelled.salvo,
                  "cancelling externally started homing from Pending keeps auto_home_cancel false");

            remote.right = Switch::Up;
            remote.left = Switch::Middle;
            mechanism = ReadyMechanism();
            ModeCommand recovered = update_tick(flow, mode, remote, referee, mechanism, false);
            Check(!recovered.salvo && !recovered.auto_home_cancel && !recovered.auto_home_aim &&
                      !recovered.auto_home_slider,
                  "recovering after cancelled external homing never replays salvo");
        }
    }
    {
        // 自动归零等待态与完成同拍消费 fire，Idle 正常单发 fire 不受影响
        ModeLogic mode;
        MatchFlow flow;
        RemoteInput remote;
        remote.online = true;
        remote.right = Switch::Up;
        remote.left = Switch::Middle;
        RefereeInput referee;
        MatchMechanism mechanism;
        mechanism.motors_online = true;
        update_tick(flow, mode, remote, referee, mechanism, false);

        remote.left = Switch::Down;
        ModeCommand start = update_tick(flow, mode, remote, referee, mechanism, false);
        Check(start.auto_home_aim && !start.salvo && !start.fire,
              "auto-home starts aim before fire consumption checks");

        mechanism.homing = true;
        remote.left = Switch::Middle;
        update_tick(flow, mode, remote, referee, mechanism, false);
        remote.left = Switch::Up;
        ModeCommand wait_aim_fire = update_tick(flow, mode, remote, referee, mechanism, false);
        Check(!wait_aim_fire.fire && !wait_aim_fire.salvo,
              "fire edge during WaitAim is consumed");

        remote.left = Switch::Middle;
        mechanism.aim_homed = true;
        mechanism.homing = false;
        ModeCommand slider_req = update_tick(flow, mode, remote, referee, mechanism, false);
        Check(slider_req.auto_home_slider && !slider_req.salvo && !slider_req.fire,
              "auto-home advances to WaitSlider");

        mechanism.homing = true;
        remote.left = Switch::Up;
        ModeCommand wait_slider_fire = update_tick(flow, mode, remote, referee, mechanism, false);
        Check(!wait_slider_fire.fire && !wait_slider_fire.salvo,
              "fire edge during WaitSlider is consumed");

        remote.left = Switch::Middle;
        update_tick(flow, mode, remote, referee, mechanism, false);
        mechanism.slider_homed = true;
        mechanism.all_homed = true;
        mechanism.homing = false;
        remote.left = Switch::Up;
        ModeCommand done = update_tick(flow, mode, remote, referee, mechanism, false);
        Check(done.salvo && !done.fire && !done.auto_home_aim && !done.auto_home_slider,
              "auto-home completion emits salvo without leaking same-tick fire");

        // 退让等待中也消费 fire，完成同拍仍只发 salvo
        remote.left = Switch::Middle;
        mechanism.homing = true;
        update_tick(flow, mode, remote, referee, mechanism, false);
        remote.left = Switch::Down;
        ModeCommand retreat_pending = update_tick(flow, mode, remote, referee, mechanism, false);
        Check(!retreat_pending.salvo && !retreat_pending.fire,
              "retreat wait consumes salvo into Pending");
        remote.left = Switch::Middle;
        update_tick(flow, mode, remote, referee, mechanism, false);
        remote.left = Switch::Up;
        ModeCommand retreat_fire = update_tick(flow, mode, remote, referee, mechanism, false);
        Check(!retreat_fire.fire && !retreat_fire.salvo,
              "fire edge while waiting for retreat is consumed");
        remote.left = Switch::Middle;
        update_tick(flow, mode, remote, referee, mechanism, false);
        mechanism.homing = false;
        remote.left = Switch::Up;
        ModeCommand retreat_done = update_tick(flow, mode, remote, referee, mechanism, false);
        Check(retreat_done.salvo && !retreat_done.fire,
              "retreat completion emits salvo without leaking same-tick fire");

        // Idle 状态（已回零及未回零且未触发 salvo）正常单发 fire 仍放行
        remote.left = Switch::Middle;
        update_tick(flow, mode, remote, referee, ReadyMechanism(), false);
        remote.left = Switch::Up;
        ModeCommand idle_homed_fire = update_tick(flow, mode, remote, referee, ReadyMechanism(), false);
        Check(idle_homed_fire.fire && !idle_homed_fire.salvo,
              "idle homed state preserves normal single-shot fire edge");

        remote.left = Switch::Middle;
        MatchMechanism unhomed_mech;
        unhomed_mech.motors_online = true;
        update_tick(flow, mode, remote, referee, unhomed_mech, false);
        remote.left = Switch::Up;
        ModeCommand idle_unhomed_fire = update_tick(flow, mode, remote, referee, unhomed_mech, false);
        Check(idle_unhomed_fire.fire && !idle_unhomed_fire.salvo,
              "idle unhomed state without salvo does not suppress fire");
    }

    // 4. 重复启动与忙时不排队
    {
        ModeLogic mode;
        MatchFlow flow;
        RemoteInput remote;
        remote.online = true;
        remote.right = Switch::Up;
        remote.left = Switch::Middle;
        RefereeInput referee;
        MatchMechanism mechanism;
        mechanism.motors_online = true;
        update_tick(flow, mode, remote, referee, mechanism, false);

        remote.left = Switch::Down;
        ModeCommand first = update_tick(flow, mode, remote, referee, mechanism, false);
        Check(first.auto_home_aim && !first.salvo, "initial salvo edge starts aim homing");

        mechanism.homing = true;
        remote.left = Switch::Middle;
        update_tick(flow, mode, remote, referee, mechanism, false);
        remote.left = Switch::Down;
        ModeCommand dup = update_tick(flow, mode, remote, referee, mechanism, false);
        Check(!dup.salvo && !dup.auto_home_aim && !dup.auto_home_slider,
              "duplicate salvo edge during auto-home is consumed without restarting or skipping stage");

        mechanism.aim_homed = true;
        mechanism.homing = false;
        ModeCommand slider = update_tick(flow, mode, remote, referee, mechanism, false);
        Check(slider.auto_home_slider && !slider.auto_home_aim && !slider.salvo,
              "auto-home continues to slider after duplicate salvo edge");

        mechanism.slider_homed = true;
        mechanism.all_homed = true;
        ModeCommand done = update_tick(flow, mode, remote, referee, mechanism, false);
        Check(done.salvo, "auto-home completes normally after duplicate salvo edge");
    }
    {
        ModeLogic mode;
        MatchFlow flow;
        RemoteInput remote;
        remote.online = true;
        remote.right = Switch::Up;
        remote.left = Switch::Middle;
        RefereeInput referee;
        MatchMechanism mechanism;
        mechanism.motors_online = true;
        mechanism.busy = true;
        update_tick(flow, mode, remote, referee, mechanism, false);

        remote.left = Switch::Down;
        ModeCommand busy_tick = update_tick(flow, mode, remote, referee, mechanism, false);
        Check(!busy_tick.auto_home_aim && !busy_tick.auto_home_slider,
              "salvo edge while busy does not start auto-home");

        mechanism.busy = false;
        ModeCommand idle_after = update_tick(flow, mode, remote, referee, mechanism, false);
        Check(!idle_after.auto_home_aim && !idle_after.auto_home_slider && !idle_after.salvo,
              "busy salvo edge is not queued after mechanism becomes idle");

        mechanism.slider_homed = mechanism.aim_homed = mechanism.all_homed = true;
        ModeCommand homed_after = update_tick(flow, mode, remote, referee, mechanism, false);
        Check(!homed_after.salvo, "busy salvo edge is never replayed even once homed");
    }

    // 5. 6 类取消/打断：无力、切手动、遥控离线、机构故障、故障复位、比赛接管（Preparing 与 InMatch）
    {
        enum class InterruptKind {
            Powerless,
            Manual,
            RemoteOffline,
            Fault,
            FaultReset,
            MatchPreparing,
            MatchInMatch,
        };
        for (InterruptKind kind : {InterruptKind::Powerless, InterruptKind::Manual,
                                   InterruptKind::RemoteOffline, InterruptKind::Fault,
                                   InterruptKind::FaultReset, InterruptKind::MatchPreparing,
                                   InterruptKind::MatchInMatch}) {
            ModeLogic mode;
            MatchFlow flow;
            RemoteInput remote;
            remote.online = true;
            remote.right = Switch::Up;
            remote.left = Switch::Middle;
            RefereeInput referee;
            MatchMechanism mechanism;
            mechanism.motors_online = true;
            update_tick(flow, mode, remote, referee, mechanism, false);

            remote.left = Switch::Down;
            ModeCommand start = update_tick(flow, mode, remote, referee, mechanism, false);
            Check(start.auto_home_aim && !start.salvo, "auto-home starts before interruption");

            mechanism.homing = true;
            update_tick(flow, mode, remote, referee, mechanism, false);

            ModeCommand interrupted;
            bool competition = false;
            switch (kind) {
                case InterruptKind::Powerless:
                    remote.right = Switch::Down;
                    interrupted = update_tick(flow, mode, remote, referee, mechanism, false);
                    break;
                case InterruptKind::Manual:
                    remote.right = Switch::Middle;
                    interrupted = update_tick(flow, mode, remote, referee, mechanism, false);
                    break;
                case InterruptKind::RemoteOffline:
                    remote.online = false;
                    interrupted = update_tick(flow, mode, remote, referee, mechanism, false);
                    break;
                case InterruptKind::Fault:
                    mechanism.fault = SafetyFault::Timeout;
                    interrupted = update_tick(flow, mode, remote, referee, mechanism, false);
                    break;
                case InterruptKind::FaultReset:
                    interrupted = mode.Update(remote, referee, 0.01);
                    interrupted.fault_reset = true;
                    flow.Update(interrupted, remote, referee, mechanism, false, 0.01);
                    break;
                case InterruptKind::MatchPreparing:
                    competition = true;
                    referee = MatchReferee(Stage::Preparing);
                    interrupted = update_tick(flow, mode, remote, referee, mechanism, true);
                    break;
                case InterruptKind::MatchInMatch:
                    competition = true;
                    referee = MatchReferee(Stage::InMatch);
                    interrupted = update_tick(flow, mode, remote, referee, mechanism, true);
                    break;
            }
            Check(interrupted.auto_home_cancel && !interrupted.salvo,
                  "interruption during active auto-home emits auto_home_cancel without salvo");

            // 恢复条件后不补发 salvo，且 auto_home_cancel 不粘滞
            remote.online = true;
            remote.right = Switch::Up;
            remote.left = Switch::Middle;
            referee = competition ? MatchReferee(Stage::NotStarted) : RefereeInput{};
            mechanism.fault = SafetyFault::None;
            mechanism.homing = false;
            mechanism.aim_homed = mechanism.slider_homed = mechanism.all_homed = true;
            ModeCommand recovered = update_tick(flow, mode, remote, referee, mechanism, competition);
            Check(!recovered.salvo && !recovered.auto_home_cancel && !recovered.auto_home_aim &&
                      !recovered.auto_home_slider,
                  "recovering after interrupted auto-home never replays salvo");
        }
    }

    // 6. SliderMustHold 拒绝终止
    {
        ModeLogic mode;
        MatchFlow flow;
        RemoteInput remote;
        remote.online = true;
        remote.right = Switch::Up;
        remote.left = Switch::Middle;
        RefereeInput referee;
        MatchMechanism mechanism;
        mechanism.motors_online = true;
        mechanism.aim_homed = true;
        update_tick(flow, mode, remote, referee, mechanism, false);

        remote.left = Switch::Down;
        ModeCommand slider_req = update_tick(flow, mode, remote, referee, mechanism, false);
        Check(slider_req.auto_home_slider && !slider_req.salvo,
              "slider home requested before hardware rejection");

        flow.RejectAutoHome();

        for (int i = 0; i < 5; ++i) {
            ModeCommand retry = update_tick(flow, mode, remote, referee, mechanism, false);
            Check(!retry.auto_home_slider && !retry.salvo,
                  "rejected auto-home does not retry auto_home_slider");
        }

        mechanism.slider_homed = true;
        mechanism.all_homed = true;
        ModeCommand homed_later = update_tick(flow, mode, remote, referee, mechanism, false);
        Check(!homed_later.salvo, "rejected auto-home never fires salvo even if all_homed later becomes true");

        remote.left = Switch::Middle;
        update_tick(flow, mode, remote, referee, mechanism, false);
        remote.left = Switch::Down;
        ModeCommand fresh_edge = update_tick(flow, mode, remote, referee, mechanism, false);
        Check(fresh_edge.salvo, "a new salvo edge can restart after RejectAutoHome");
    }

    // 7. 结合生产 MotorAxis 反馈验证停机交接与 StartHome() 时序
    {
        auto axis_homing = [](const MotorAxis &axis) {
            return axis.State() == HomeState::Seeking || axis.State() == HomeState::Retreating;
        };
        auto hw_axis_step = [](MotorAxis &slider, const ModeCommand &cmd) {
            if (cmd.leave_manual || cmd.auto_home_cancel) {
                slider.Stop();
            }
            if (cmd.auto_home_slider) {
                Check(slider.StartHome(), "slider axis accepts StartHome after stop handoff");
            }
        };

        // 7a. 手动切自动（同拍 leave_manual=true 停机）+ salvo 启动 StartHome，后续周期不打断寻零/退让
        MotorAxis slider(SliderConfig());
        slider.Feedback(12345, 0);
        ModeLogic mode;
        MatchFlow flow;
        RemoteInput remote;
        remote.online = true;
        remote.right = Switch::Middle;
        remote.left = Switch::Middle;
        RefereeInput referee;

        auto mech_from_axis = [&slider, &axis_homing]() {
            MatchMechanism m;
            m.motors_online = true;
            m.aim_homed = true;
            m.slider_homed = slider.Homed();
            m.all_homed = slider.Homed();
            m.homing = axis_homing(slider);
            return m;
        };

        // 手动模式下先建立点动速度，验证切自动先发 leave_manual 停机，下一拍 salvo 启动 StartHome，后续周期不打断寻零/退让
        update_tick(flow, mode, remote, referee, mech_from_axis(), false);
        Check(slider.Jog(0.05), "manual jog starts before switching to automatic");
        slider.Update(0.001, true, true);

        remote.right = Switch::Up;
        ModeCommand handoff = update_tick(flow, mode, remote, referee, mech_from_axis(), false);
        Check(handoff.leave_manual && !handoff.auto_home_slider && !handoff.salvo,
              "manual-to-automatic sends leave_manual to stop manual jog before salvo");
        hw_axis_step(slider, handoff);
        Check(slider.Update(0.001, true, true) == 0 && !axis_homing(slider),
              "Stop on leave_manual halts manual jog before StartHome");

        remote.left = Switch::Down;
        ModeCommand start_home = update_tick(flow, mode, remote, referee, mech_from_axis(), false);
        Check(!start_home.leave_manual && start_home.auto_home_slider && !start_home.salvo,
              "salvo edge after entering automatic emits auto_home_slider without leave_manual");
        hw_axis_step(slider, start_home);
        Check(slider.State() == HomeState::Seeking && axis_homing(slider),
              "slider enters Seeking once StartHome runs after leave_manual stop");

        // 同拍同时出现 leave_manual 与 auto_home_slider 时，先 Stop 再 StartHome 仍能进入 Seeking
        {
            MotorAxis same_tick(SliderConfig());
            same_tick.Feedback(12345, 0);
            Check(same_tick.Jog(0.05), "jog starts before same-tick handoff");
            same_tick.Update(0.001, true, true);
            ModeCommand cmd;
            cmd.mode = Mode::Automatic;
            cmd.leave_manual = true;
            cmd.salvo = true;
            RemoteInput auto_r;
            auto_r.online = true;
            auto_r.right = Switch::Up;
            auto_r.left = Switch::Down;
            MatchFlow same_flow;
            MatchMechanism same_mech;
            same_mech.motors_online = true;
            same_mech.aim_homed = true;
            same_flow.Update(cmd, auto_r, referee, same_mech, false, 0.01);
            Check(cmd.leave_manual && cmd.auto_home_slider && !cmd.salvo,
                  "same-tick leave_manual and salvo produces auto_home_slider");
            hw_axis_step(same_tick, cmd);
            Check(same_tick.State() == HomeState::Seeking && axis_homing(same_tick),
                  "same-tick Stop before StartHome leaves slider in Seeking");
        }

        // 驱动到堵转进入 Retreating，再完成退让直至发射 salvo
        bool saw_retreating = false;
        bool saw_salvo = false;
        for (int tick = 0; tick < 1000 && !saw_salvo; ++tick) {
            for (int sub = 0; sub < 10; ++sub) {
                if (slider.State() == HomeState::Retreating) {
                    saw_retreating = true;
                    slider.Feedback(slider.PositionToCounts(slider.Target()), 0);
                } else {
                    slider.Feedback(12345, 0);
                }
                slider.Update(0.001, true, true);
            }
            ModeCommand cmd = update_tick(flow, mode, remote, referee, mech_from_axis(), false);
            Check(!cmd.leave_manual && !cmd.auto_home_cancel,
                  "subsequent automatic ticks do not emit leave_manual or cancel during homing");
            hw_axis_step(slider, cmd);
            if (cmd.salvo) {
                saw_salvo = true;
            }
        }
        Check(saw_retreating && slider.Homed() && !axis_homing(slider) && saw_salvo,
              "production MotorAxis completes seek and retreat and MatchFlow emits salvo");

        // 7b. Seeking 与 Retreating 期间 auto_home_cancel=true 调用 Stop() 后轴 Homing 状态立即为 false
        for (HomeState target_state : {HomeState::Seeking, HomeState::Retreating}) {
            MotorAxis cancel_axis(SliderConfig());
            cancel_axis.Feedback(12345, 0);
            ModeLogic cancel_mode;
            MatchFlow cancel_flow;
            RemoteInput r;
            r.online = true;
            r.right = Switch::Up;
            r.left = Switch::Middle;
            auto make_mech = [&cancel_axis, &axis_homing]() {
                MatchMechanism m;
                m.motors_online = true;
                m.aim_homed = true;
                m.slider_homed = cancel_axis.Homed();
                m.all_homed = cancel_axis.Homed();
                m.homing = axis_homing(cancel_axis);
                return m;
            };
            update_tick(cancel_flow, cancel_mode, r, referee, make_mech(), false);
            r.left = Switch::Down;
            ModeCommand start_cmd = update_tick(cancel_flow, cancel_mode, r, referee, make_mech(), false);
            hw_axis_step(cancel_axis, start_cmd);
            Check(cancel_axis.State() == HomeState::Seeking && axis_homing(cancel_axis),
                  "axis starts seeking before cancel test");

            if (target_state == HomeState::Retreating) {
                for (int i = 0; i < 1000 && cancel_axis.State() == HomeState::Seeking; ++i) {
                    cancel_axis.Feedback(12345, 0);
                    cancel_axis.Update(0.001, true, true);
                }
                Check(cancel_axis.State() == HomeState::Retreating && axis_homing(cancel_axis),
                      "axis enters retreating before cancel test");
            }

            r.right = Switch::Down; // 无力打断
            ModeCommand cancel_cmd = update_tick(cancel_flow, cancel_mode, r, referee, make_mech(), false);
            Check(cancel_cmd.auto_home_cancel && !cancel_cmd.salvo,
                  "powerless during MotorAxis homing emits auto_home_cancel");
            hw_axis_step(cancel_axis, cancel_cmd);
            Check(!axis_homing(cancel_axis),
                  "calling Stop on auto_home_cancel immediately clears MotorAxis homing state");
        }

        // PitchConfig 处于 Retreating 时执行 LauncherHardware::StopMotors 同款逻辑，验证 homing 立即清除
        {
            AxisConfig pitch_config{
                kM3508Ratio * kEncoderRange / kPitchLead, kPitchBottom, kPitchTopLimit,
                kPitchTop, kPitchHomeSpeed, kHomeRetreat, 0.001, 1,
                kPitchCurrentCap, 16384, kPitchPos, kPitchSpeed};
            pitch_config.home_current_fraction = kPitchHomeCurrentFraction;
            pitch_config.home_stall_time = kPitchHomeStallTime;
            pitch_config.home_seek_limit = kPitchHomeSeekLimit;
            pitch_config.hold_on_release = true;

            MotorAxis pitch(pitch_config);
            pitch.Feedback(12345, 0);
            Check(pitch.StartHome() && pitch.State() == HomeState::Seeking && axis_homing(pitch),
                  "pitch starts seeking before retreating stop test");
            for (int i = 0; i < 2000 && pitch.State() == HomeState::Seeking; ++i) {
                pitch.Feedback(12345, 0);
                pitch.Update(0.001, true, true);
            }
            Check(pitch.State() == HomeState::Retreating && axis_homing(pitch),
                  "pitch enters retreating before StopMotors handoff");
            if (!pitch.HoldPosition()) {
                pitch.Stop();
            }
            Check(!axis_homing(pitch) && pitch.State() == HomeState::Idle && !pitch.Homed(),
                  "StopMotors fallback Stop() during pitch retreating immediately clears homing state");
        }
    }
}

namespace {
AxisConfig DualYawConfig() {
    AxisConfig c{kM2006Ratio * kEncoderRange / (2 * kPi), -kYawMaxSpan, kYawMaxSpan,
        0, kYawHomeSpeed, kYawBackoff, kYawTolerance, -1, kYawCurrentCap, 10000, kYawPos, kYawSpeed};
    c.dual_end_home = true;
    c.home_current_fraction = static_cast<double>(kYawHomeCurrent) / kYawCurrentCap;
    c.home_timeout = kYawHomeTimeout;
    c.home_seek_limit = kYawMaxSpan;
    c.center_speed = kYawHomeSpeed;
    c.end_margin = kYawEndMargin;
    c.min_span = kYawMinSpan;
    c.max_span = kYawMaxSpan;
    c.backoff_timeout = kYawBackoffTimeout;
    c.center_settle_time = kYawCenterSettleTime;
    c.contact_counts = kYawContactCounts;
    c.contact_rpm = kYawContactRpm;
    c.contact_time = kYawContactTime;
    c.hold_on_release = true;
    return c;
}
// Constructive current-driven plant: rotor speed follows current with inertia, hard stops clamp position.
struct DualPlant {
    AxisConfig c = DualYawConfig();
    MotorAxis axis{c};
    double x = 0, rpm = 0, low = -3 * 2 * kPi, high = 5 * 2 * kPi;
    int command = 0;
    bool blocked = false;
    RotorCounter counter;
    bool wrapped_feedback = false;
    int ticks = 0, feedback_divisor = 1;
    void Step(bool enabled = true, bool online = true) {
        constexpr double dt = 0.001;
        rpm += (command * 1.0 - rpm) * 0.04;
        double next = x + rpm * kEncoderRange / (60 * c.counts_per_unit) * dt;
        if (blocked || next < low || next > high) { next = Clamp(next, low, high); if (blocked) { next = x; } rpm = 0; }
        x = next;
        if (++ticks % feedback_divisor == 0) {
            if (wrapped_feedback) {
                const auto count = static_cast<long long>(std::llround(x * c.counts_per_unit));
                counter.Update(static_cast<std::uint16_t>((count % 8192 + 8192) % 8192));
                axis.Feedback(static_cast<double>(counter.Counts()), rpm);
            } else { axis.Feedback(x * c.counts_per_unit, rpm); }
        }
        command = axis.Update(dt, enabled, online);
        Check(std::abs(command) <= (axis.Homed() ? kYawCurrentCap : kYawHomeCurrent), "dual current cap");
    }
    void Start() {
        if (wrapped_feedback) { counter.Update(0); }
        axis.Feedback(x * c.counts_per_unit, rpm); Check(axis.StartHome(), "dual start");
    }
    void Until(DualHomeStage stage) {
        for (int i = 0; i < 1000000 && axis.DualStage() != stage && axis.State() != HomeState::Failed; ++i) { Step(); }
        Check(axis.DualStage() == stage, "dual requested stage reached");
    }
    void Finish() {
        for (int i = 0; i < 1000000 && !axis.Homed() && axis.State() != HomeState::Failed; ++i) { Step(); }
        Check(axis.Homed(), "dual plant completes midpoint");
        Check(std::fabs(axis.Position()) < kYawTolerance && axis.BoundariesValid(), "dual centered and bounded");
        Check(Near(axis.HomeSpan(), high - low, 0.001), "dual measured span");
        Check(Near(axis.PositionToCounts(0) / c.counts_per_unit, (low + high) / 2, 0.001), "dual raw arithmetic midpoint");
    }
};
void TestDualYaw() {
    { DualPlant p; p.wrapped_feedback = true; p.feedback_divisor = 10; p.Start(); p.Finish(); }
    Check(Near(kYawHomeSpeed * 60 * kM2006Ratio / (2 * kPi), 7200), "yaw exact 7200rpm");
    MotorAxis empty(DualYawConfig());
    Check(!empty.StartHome() && !empty.HomeAt(0), "dual no default feedback or synthetic home");
    for (double start : {0.0, -6 * kPi, 10 * kPi, -70 * kPi}) {
        DualPlant p;
        if (start < p.low) { p.low = -80 * kPi; p.high = -60 * kPi; }
        p.x = start;
        p.Start(); p.Until(DualHomeStage::Centering);
        Check(!p.axis.Homed() && p.axis.State() == HomeState::Retreating, "centering not early homed");
        p.Finish();
        Check(p.axis.SetTarget(1e6) && Near(p.axis.Target(), p.axis.Maximum()), "learned SetTarget clamp");
        Check(p.axis.RampTo(-1e6, kYawHomeSpeed) && p.axis.Target() >= p.axis.Minimum() &&
              p.axis.Target() <= p.axis.Maximum(), "learned RampTo initializes from bounded feedback");
        Check(p.axis.HoldPosition() && p.axis.Settled(kYawTolerance, kYawVelocityTolerance), "manual mode hold settled");
        Check(p.axis.Jog(kYawHomeSpeed) && p.axis.Jog(0), "manual release holds");
        const double center_counts = p.axis.PositionToCounts(0);
        p.axis.Feedback(p.axis.PositionToCounts(p.axis.Maximum()), 0);
        p.axis.Jog(kYawHomeSpeed);
        Check(p.axis.Update(0.001, true, true) <= 0, "learned Jog does not drive beyond upper bound");
        p.axis.HoldPosition();
        Check(Near(p.axis.Target(), p.axis.Maximum()), "learned hold clips upper boundary");
        p.axis.Feedback(center_counts, 0);
        p.axis.RampTo(-1e6, kYawHomeSpeed);
        for (int i = 0; i < 10000; ++i) { p.axis.Feedback(center_counts, 0); p.axis.Update(0.001, true, true); }
        Check(p.axis.Target() >= p.axis.Minimum(), "learned ramp never crosses lower bound");
        p.Start(); Check(!p.axis.BoundariesValid(), "repeat clears learned boundary"); p.Finish();
        p.Step(true, false);
        Check(!p.axis.Homed() && !p.axis.BoundariesValid(), "offline invalidates completed home");
        p.Step(); Check(p.command == 0, "reconnect does not restart");
    }
    for (auto stage : {DualHomeStage::SeekFirst, DualHomeStage::BackoffFirst, DualHomeStage::SeekSecond,
                       DualHomeStage::BackoffSecond, DualHomeStage::Centering}) {
        for (int stop = 0; stop < 3; ++stop) {
            DualPlant p; p.Start(); p.Until(stage);
            if (stop == 0) { p.axis.Stop(); } else { p.Step(stop != 1, stop != 2); }
            Check(p.axis.State() == HomeState::Idle && !p.axis.BoundariesValid(), "each stage cancel clears measurement");
            p.Step(); Check(p.command == 0 && !p.axis.Homed(), "each stage no auto-resume");
        }
    }
    for (auto stage : {DualHomeStage::BackoffFirst, DualHomeStage::BackoffSecond, DualHomeStage::Centering}) {
        DualPlant p; p.Start(); p.Until(stage); p.blocked = true;
        for (int i = 0; i < 31000 && p.axis.State() != HomeState::Failed; ++i) { p.Step(); }
        Check(p.axis.State() == HomeState::Failed && p.axis.DualFault() ==
              (stage == DualHomeStage::Centering ? DualHomeFault::CenterBlocked : DualHomeFault::BackoffBlocked), "blocked exact diagnosis");
        p.axis.ClearFault(); p.blocked = false; p.Start(); p.Finish();
    }
    { DualPlant p; p.high = p.low + 3 * 2 * kPi; p.x = p.low; p.Start();
      for (int i = 0; i < 100000 && p.axis.State() != HomeState::Failed; ++i) { p.Step(); }
      Check(p.axis.DualFault() == DualHomeFault::SpanShort, "short span rejected"); }
    { DualPlant p; p.low = -1000; p.Start();
      for (int i = 0; i < 1000000 && p.axis.State() != HomeState::Failed; ++i) { p.Step(); }
      Check(p.axis.DualFault() == DualHomeFault::Overrun, "no end seek overrun"); }
    { DualPlant p; p.low = 0; p.high = 90.3 * 2 * kPi; p.x = 0; p.Start();
      for (int i = 0; i < 1000000 && p.axis.State() != HomeState::Failed; ++i) { p.Step(); }
      Check(p.axis.DualFault() == DualHomeFault::SpanLong,
            "overlong span rejected without increasing current"); }
    { MotorAxis a(DualYawConfig()); a.Feedback(0, 0); a.StartHome();
      for (int i = 0; i < 1001000 && a.State() != HomeState::Failed; ++i) { a.Feedback(0, 600); a.Update(0.001, true, true); }
      Check(a.DualFault() == DualHomeFault::Timeout, "simulated total 1000s timeout"); }
    { MotorAxis a(DualYawConfig()); a.Feedback(0, 0); a.StartHome();
      for (int i = 0; i < 2000; ++i) { a.Update(0.001, true, true); }
      Check(a.DualStage() == DualHomeStage::SeekFirst, "stale feedback never endpoint");
      for (int i = 0; i < 2000; ++i) { a.Feedback(i * 10, 0); a.Update(0.001, true, true); }
      Check(a.DualStage() == DualHomeStage::SeekFirst, "position moving despite rpm zero not endpoint"); }
    // MatchFlow starts the actual axis rather than observing a prestarted home.
    { DualPlant p; p.Start(); p.Until(DualHomeStage::Centering);
      const double zero = p.axis.PositionToCounts(0);
      for (int i = 0; i < 30000; ++i) { p.axis.Feedback(zero, 6); p.axis.Update(0.001, true, true); }
      Check(!p.axis.Homed(), "center position without low speed not homed");
      for (int i = 0; i < 299; ++i) { p.axis.Feedback(zero, 0); p.axis.Update(0.001, true, true); }
      Check(!p.axis.Homed(), "center under 0.3s not homed");
      p.axis.Feedback(zero, 6); p.axis.Update(0.001, true, true);
      for (int i = 0; i < 299; ++i) { p.axis.Feedback(zero, 0); p.axis.Update(0.001, true, true); }
      Check(!p.axis.Homed(), "center moving sample resets settling");
      for (int i = 0; i < 10; ++i) { p.axis.Feedback(zero, 0); p.axis.Update(0.001, true, true); }
      Check(p.axis.Homed(), "center fresh stable samples complete home"); }
    { DualPlant p; MatchFlow flow; RemoteInput r; r.online = true; r.right = Switch::Up;
      RefereeInput f; MatchMechanism m; m.motors_online = true; m.fault = SafetyFault::None;
      for (int i = 0; i < 300000 && !p.axis.Homed(); ++i) {
          p.Step(); if (i % 10) { continue; }
          m.aim_homed = p.axis.Homed(); m.homing = p.axis.State() == HomeState::Seeking || p.axis.State() == HomeState::Retreating;
          ModeCommand cmd; cmd.mode = Mode::Automatic; cmd.salvo = i == 0;
          flow.Update(cmd, r, f, m, false, 0.01);
          if (cmd.auto_home_aim) { p.Start(); }
          Check(!cmd.auto_home_slider || p.axis.Homed(), "4f actual yaw blocks slider through centering");
      }
      Check(p.axis.Homed(), "4f actual yaw completes");
      m.aim_homed = true; m.homing = false;
      ModeCommand cmd; cmd.mode = Mode::Automatic; flow.Update(cmd, r, f, m, false, 0.01);
      Check(cmd.auto_home_slider, "4f slider starts after actual yaw center"); }
    { DualPlant p; p.Start(); p.Finish();
      for (bool jogging : {false, true}) {
          if (jogging) { p.axis.Jog(kYawHomeSpeed); }
          p.axis.Feedback(p.x * p.c.counts_per_unit, 0);
          Check(p.axis.Update(0.001, false, true) == 0, "homed disabled outputs zero");
          p.axis.Update(0.001, true, true);
          Check(p.axis.Homed() && p.axis.BoundariesValid() &&
                p.axis.Settled(kYawTolerance, kYawVelocityTolerance), "homed reenable remains aimed");
          const double held = p.axis.PositionToCounts(p.axis.Target());
          p.axis.Feedback(held + p.c.counts_per_unit, 0);
          Check(p.axis.Update(0.001, true, true) != 0, "reenabled axis restores hold current");
          p.axis.Feedback(held, 0);
      } }
    { MotorAxis a(DualYawConfig()); a.Feedback(0, 0);
      for (double direction : {-1.0, 1.0}) {
          Check(a.Jog(direction * 2 * kYawHomeSpeed), "unhomed dual jog both directions");
          Check(std::abs(a.Update(0.001, true, true)) <= kYawHomeCurrent && !a.Homed(), "unhomed jog cap and no calibration");
          a.Jog(0); Check(a.Update(0.001, true, true) == 0, "unhomed jog release zero");
      } }
    for (auto stage : {DualHomeStage::BackoffFirst, DualHomeStage::BackoffSecond}) {
        DualPlant p; p.Start(); p.Until(stage);
        const double counts = p.x * p.c.counts_per_unit;
        for (int i = 0; i < 30002 && p.axis.State() != HomeState::Failed; ++i) {
            p.axis.Feedback(counts, 6); p.axis.Update(0.001, true, true);
        }
        Check(p.axis.DualFault() == DualHomeFault::BackoffBlocked, "backoff 30 second timeout without contact");
    }
    for (auto stage : {DualHomeStage::BackoffFirst, DualHomeStage::BackoffSecond}) {
        DualPlant p; p.Start(); p.Until(stage);
        const double direction = stage == DualHomeStage::BackoffFirst ? 1 : -1;
        p.axis.Feedback((p.x + direction) * p.c.counts_per_unit, 0);
        Check(p.axis.Update(0.001, true, true) * direction >= 0, "elastic backoff never pulls toward hard end");
    }
}
}
void TestHostProtocol() {
    {
        HostActuatorArbitrator arb;
        ActuatorGateContext c;
        c.mode = Mode::Manual; c.host_active = true; c.state.remote_online = true;
        c.lock_pulse = 1500; c.state.at_bottom = true;
        c.state.slider_homed = true; c.state.slider = kSliderPark - 0.02;
        Check(Safety::LockOpenAllowed(c.state) && Safety::SliderMustHold(c.state), "lock gate test isolates slider hold");
        Check(arb.Decide({2, 1, 1800, 0}, c).ack.status == 4, "slider hold blocks otherwise allowed lock opening");
        TelemetryFastPayload p;
        p.lock_pulse_us = 0x1234; p.crank_pulse_us = 0x5678; p.arm_target_rad = 1.0f;
        p.arm_raw = 0x1fff; p.actuator_lease_mask = 5; p.actuator_flags = 7;
        std::array<std::uint8_t, kStudioMaxPayload> bytes{};
        Check(EncodeTelemetryFast(p, bytes.data(), bytes.size()) == 103, "extended telemetry exact length");
        const std::array<std::uint8_t, 12> tail{{0x34,0x12,0x78,0x56,0,0,0x80,0x3f,0xff,0x1f,5,7}};
        Check(std::equal(tail.begin(), tail.end(), bytes.begin() + 91), "extended telemetry exact little endian tail offsets");
    }
    {
        ActuatorGateContext good;
        good.mode = Mode::Manual; good.state.remote_online = true; good.host_active = true;
        good.arm_online = true; good.arm_homed = true;
        ActuatorCmdPayload cmd{3, 1, 1500, 0};
        for (int gate = 0; gate < 8; ++gate) {
            auto c = good;
            if (gate == 0) c.mode = Mode::Automatic;
            if (gate == 1) c.state.remote_online = false;
            if (gate == 2) c.state.fault = SafetyFault::InvalidInput;
            if (gate == 3) c.match_override = true;
            if (gate == 4) c.estop = true;
            if (gate == 5) c.sequence_busy = true;
            if (gate == 6) c.any_axis_homing = true;
            if (gate == 7) c.host_active = false;
            HostActuatorArbitrator arb;
            Check(arb.Decide(cmd, good).ack.status == 0, "gate test acquires lease");
            Check(arb.Decide(cmd, c).ack.status == 2 && arb.LeaseMask() == 0, "all global gates reject and clear leases");
        }
        HostActuatorArbitrator arb;
        auto c = good; c.crank_installed = false;
        Check(arb.Decide(cmd, c).ack.status == 1, "uninstalled crank rejected");
        for (int op : {0, 2}) {
            cmd.op = 1; arb.Decide(cmd, good); cmd.op = static_cast<std::uint8_t>(op);
            Check(arb.Decide(cmd, good).ack.status == 0 && arb.LeaseMask() == 0, "release and stop revoke lease");
        }
        std::array<std::uint8_t, 10> raw{{3, 1, 0, 128, 187, 68, 0, 0, 72, 67}};
        ActuatorCmdPayload decoded;
        Check(DecodeActuatorCmd(raw.data(), raw.size(), decoded) && decoded.value == 1500 && decoded.speed == 200, "actuator little endian command ABI");
        Check(!DecodeActuatorCmd(raw.data(), 9, decoded), "actuator command requires ten bytes");
        ActuatorAckPayload ack{9, 3, 1, 4, 1500, 12};
        Check(EncodeActuatorAck(ack, raw.data(), raw.size()) == 10 && raw[0] == 9 && raw[3] == 4 && raw[8] == 12, "actuator ack byte layout");
        for (double pulse = 500; pulse <= 2500; pulse += 10) {
            Check(Near(ServoRamp::PulseUs(ServoRamp::AngleFromPulseUs(pulse, kServoRange, -1), kServoRange, -1), pulse), "reversed servo pulse inverse");
        }
        Check(arb.Decide({1, 1, static_cast<float>(kArmMin), 0}, good).ack.status == 0, "arm min float32 boundary accepted");
        Check(arb.Decide({1, 1, static_cast<float>(kArmMax), 0}, good).ack.status == 0, "arm max float32 boundary accepted");
        Check(arb.Decide({1, 1, static_cast<float>(kArmMin - Radians(0.1)), 0}, good).ack.status == 3, "arm below min rejected");
        Check(arb.Decide({1, 1, static_cast<float>(kArmMax + Radians(0.1)), 0}, good).ack.status == 3, "arm above max rejected");
    }
    HostFrameParser parser;
    StudioFrame s_out;
    VisionFrameRaw v_out;

    // 1. 正常 Studio 帧 + 半包逐字节 + 粘包
    std::array<std::uint8_t, kStudioMaxFrameSize> f1{}, f2{};
    const std::uint8_t p1[2] = {50, 1};
    const std::size_t n1 = BuildStudioFrame(HostMsgType::HelloHeartbeat, 7, p1, 2, f1.data(), f1.size());
    Check(n1 == 10, "studio hello frame length");

    std::uint8_t p2[6] = {10, 0, 0, 0, 0, 0};
    const std::size_t n2 = BuildStudioFrame(HostMsgType::ParamSet, 8, p2, 6, f2.data(), f2.size());
    Check(n2 == 14, "studio param_set frame length");

    std::vector<std::uint8_t> stream;
    stream.push_back(0xAA); // 假帧头噪声
    stream.push_back(0x12);
    stream.insert(stream.end(), f1.begin(), f1.begin() + n1);
    stream.insert(stream.end(), f2.begin(), f2.begin() + n2);

    int studio_hits = 0;
    for (std::uint8_t b : stream) {
        const auto res = parser.FeedByte(b, s_out, v_out);
        if (res == HostFrameParser::Result::Studio) {
            ++studio_hits;
            if (studio_hits == 1) {
                Check(s_out.type == HostMsgType::HelloHeartbeat && s_out.seq == 7 && s_out.len == 2,
                      "first studio frame decoded");
                HelloHeartbeatPayload hp;
                Check(DecodeHelloHeartbeat(s_out.payload.data(), s_out.len, hp) &&
                      hp.telem_hz == 50 && hp.flags == 1, "hello payload decoded");
            } else if (studio_hits == 2) {
                Check(s_out.type == HostMsgType::ParamSet && s_out.seq == 8 && s_out.len == 6,
                      "second coalesced studio frame decoded");
            }
        }
    }
    Check(studio_hits == 2, "noise + coalesced frames parsed cleanly");

    // 2. 0xA5 视觉帧与 CRC 错误自同步
    std::array<std::uint8_t, kVisionFrameSize> vis{};
    vis[0] = kVisionMagic;
    vis[1] = 1;
    const std::uint16_t v_crc = ModbusCrc16(vis.data(), kVisionFrameSize - 2);
    vis[kVisionFrameSize - 2] = static_cast<std::uint8_t>(v_crc & 0xFFu);
    vis[kVisionFrameSize - 1] = static_cast<std::uint8_t>((v_crc >> 8) & 0xFFu);

    std::array<std::uint8_t, kStudioMaxFrameSize> bad_f1 = f1;
    bad_f1[n1 - 1] ^= 0xFFu; // 破坏 CRC
    int vis_hits = 0;
    for (std::size_t i = 0; i < n1; ++i) {
        Check(parser.FeedByte(bad_f1[i], s_out, v_out) == HostFrameParser::Result::None,
              "corrupted studio frame rejected");
    }
    Check(parser.CrcErrors() >= 1, "crc error counted");
    for (std::uint8_t b : vis) {
        if (parser.FeedByte(b, s_out, v_out) == HostFrameParser::Result::Vision) { ++vis_hits; }
    }
    Check(vis_hits == 1 && parser.VisionFrames() == 1, "vision 0xA5 frame coexists and recovers");

    // 3. TelemetryFast 载荷长度检查 (<= 96 B)
    TelemetryFastPayload tf{};
    tf.timestamp_ms = 123456;
    tf.yaw_pos = 1.25f;
    std::array<std::uint8_t, kStudioMaxPayload> tf_buf{};
    const std::size_t tf_len = EncodeTelemetryFast(tf, tf_buf.data(), tf_buf.size());
    Check(tf_len == 103 && tf_len <= kStudioMaxPayload, "telemetry fast payload is 103B within payload limit");

    // 4. 5c RS485 配置协议 0x30~0x33 编解码与校验
    const std::uint8_t cfg_raw[4] = {0x07, 2, 1, 0};
    Rs485CfgWritePayload cfg_w{};
    Check(DecodeRs485CfgWrite(cfg_raw, 4, cfg_w) && IsValidRs485CfgWrite(cfg_w) &&
              cfg_w.flags == 0x07 && cfg_w.ad_speed == 2 && cfg_w.filter == 1 && cfg_w.zero_track == 0,
          "decode valid 0x31 Rs485CfgWrite");
    Rs485CfgWritePayload cfg_bad{};
    Check(!DecodeRs485CfgWrite(cfg_raw, 3, cfg_bad), "reject short 0x31 payload");
    cfg_bad = {0x00, 2, 1, 0};
    Check(!IsValidRs485CfgWrite(cfg_bad), "reject flags==0");
    cfg_bad = {0x08, 2, 1, 0};
    Check(!IsValidRs485CfgWrite(cfg_bad), "reject reserved write bits");
    cfg_bad = {0x01, 3, 1, 0};
    Check(!IsValidRs485CfgWrite(cfg_bad), "reject ad_speed > 2");
    cfg_bad = {0x02, 2, 0, 0};
    Check(!IsValidRs485CfgWrite(cfg_bad), "reject filter == 0");

    const std::uint8_t bm_raw[1] = {5};
    Rs485BaudMigratePayload bm{};
    Check(DecodeRs485BaudMigrate(bm_raw, 1, bm) && bm.target_baud_code == 5,
          "decode 0x33 Rs485BaudMigrate");
    Check(!DecodeRs485BaudMigrate(bm_raw, 0, bm), "reject empty 0x33 payload");

    Rs485CfgStatusPayload st{};
    st.status = Rs485CfgStatusCode::PartialFail;
    st.active_baud_code = 5;
    st.op_type = static_cast<std::uint8_t>(HostMsgType::Rs485BaudMigrate);
    st.flags = 0x01;
    st.right = {1, 1, 5, 0, 1, 2, 0, 0, -123, 0};
    st.left = {1, 2, 1, 0, 2, 0, 0, 0, 456, 0};
    std::array<std::uint8_t, 32> st_buf{};
    Check(EncodeRs485CfgStatus(st, st_buf.data(), st_buf.size()) == 32, "encode 0x32 32B status");
    Check(st_buf[0] == 5 && st_buf[1] == 5 && st_buf[2] == 0x33 && st_buf[3] == 0x01,
          "0x32 header bytes");
    Check(st_buf[4] == 1 && st_buf[5] == 1 && st_buf[6] == 5 &&
              st_buf[12] == static_cast<std::uint8_t>((-123) & 0xFF) &&
              st_buf[18] == 1 && st_buf[19] == 2 && st_buf[20] == 1,
          "0x32 right and left station snapshots");
}

void TestTunableParams() {
    TunableParamStore store;
    Check(store.Count() >= 30 && store.SchemaHash() != 0, "tunable param table initialized");

    float val = 0;
    Check(store.GetParam(static_cast<std::uint16_t>(ParamId::YawPosKp), val) &&
          std::fabs(val - static_cast<float>(kYawPos.kp)) < 1e-6f,
          "default param matches dart_params.hpp");

    ParamWriteGate safe_gate;
    safe_gate.mode = Mode::Manual;
    float actual = 0;
    Check(store.SetParam(static_cast<std::uint16_t>(ParamId::YawPosKp), 0.12f, safe_gate, actual) == ParamAckStatus::Ok &&
          std::fabs(actual - 0.12f) < 1e-6f,
          "manual safe write accepted");
    Check(store.PendingSwap() && store.CommitSwap(safe_gate), "double buffer swap succeeds");
    Check(std::fabs(store.Active().yaw_pos.kp - 0.12) < 1e-6, "active param updated after swap");
    float staging_after_swap = 0;
    Check(store.GetParam(static_cast<std::uint16_t>(ParamId::YawPosKp), staging_after_swap, true) &&
          std::fabs(staging_after_swap - 0.12f) < 1e-6f,
          "get param with from_staging=true after swap returns active value");

    // 运行期手动速度缩放验证
    Check(store.SetParam(static_cast<std::uint16_t>(ParamId::ManualYawSpeed),
                         static_cast<float>(kManualYawSpeed * 0.5), safe_gate, actual) == ParamAckStatus::Ok &&
          store.CommitSwap(safe_gate),
          "manual yaw speed param updated");
    ModeCommand scaled_cmd;
    scaled_cmd.yaw_rate = kManualYawSpeed;
    scaled_cmd.arm_rate = kArmSpeed;
    scaled_cmd.lock_rate = kServoSpeed;
    ApplyRuntimeManualSpeeds(scaled_cmd, store.Active());
    Check(std::fabs(scaled_cmd.yaw_rate - kManualYawSpeed * 0.5) < 1e-4,
          "runtime manual yaw speed scales yaw_rate");

    // 越界夹紧 (clamp_on_oob=true)
    Check(store.SetParam(static_cast<std::uint16_t>(ParamId::YawSpeedMaxOut), 99999.0f, safe_gate, actual) == ParamAckStatus::Clamped &&
          std::fabs(actual - static_cast<float>(kYawCurrentCap)) < 1e-3f,
          "speed max_out clamped to current cap");

    // 越界被拒 (clamp_on_oob=false) 与 NaN 被拒
    Check(store.SetParam(static_cast<std::uint16_t>(ParamId::ArmSpeedKp), 5.0f, safe_gate, actual) == ParamAckStatus::InvalidValue,
          "out of range kp rejected");
    Check(store.SetParam(static_cast<std::uint16_t>(ParamId::YawPosKp),
                         std::numeric_limits<float>::quiet_NaN(), safe_gate, actual) == ParamAckStatus::InvalidValue,
          "NaN rejected");
    Check(store.SetParam(9999, 1.0f, safe_gate, actual) == ParamAckStatus::UnknownParam,
          "unknown param rejected");

    // 安全门控拒绝测试
    const auto check_forbidden = [&](const char *label, auto mutate) {
        ParamWriteGate g = safe_gate;
        mutate(g);
        Check(store.SetParam(static_cast<std::uint16_t>(ParamId::YawPosKp), 0.08f, g, actual) == ParamAckStatus::ForbiddenState,
              label);
        Check(store.ResetAll(g) == ParamAckStatus::ForbiddenState, label);
    };
    check_forbidden("forbidden in automatic mode", [](ParamWriteGate &g) { g.mode = Mode::Automatic; });
    check_forbidden("forbidden in match_override", [](ParamWriteGate &g) { g.match_override = true; });
    check_forbidden("forbidden in estop", [](ParamWriteGate &g) { g.estop = true; });
    check_forbidden("forbidden when busy", [](ParamWriteGate &g) { g.busy = true; });
    check_forbidden("forbidden when homing", [](ParamWriteGate &g) { g.homing = true; });
    check_forbidden("forbidden when cocking", [](ParamWriteGate &g) { g.cocking = true; });
    check_forbidden("forbidden when decocking", [](ParamWriteGate &g) { g.decocking = true; });
    check_forbidden("forbidden when latched", [](ParamWriteGate &g) { g.latch_state = LatchState::Latched; });
    check_forbidden("forbidden when fault", [](ParamWriteGate &g) { g.fault = SafetyFault::Timeout; });
    check_forbidden("forbidden when slider_must_hold", [](ParamWriteGate &g) { g.slider_must_hold = true; });

    // 复位恢复默认值
    Check(store.ResetAll(safe_gate) == ParamAckStatus::Ok && store.CommitSwap(safe_gate),
          "reset all restores defaults");
    Check(std::fabs(store.Active().yaw_pos.kp - kYawPos.kp) < 1e-6, "yaw_pos.kp restored to default");
}

void TestCancelFailCrankFreezeAndServoHold() {
    // 1. Cancel() 在 prefetch_held_side_ == 0 且推杆运动中途冻结推杆目标，且不调用 SetLock。
    {
        FakeIo io;
        DartInventory inventory;
        inventory.ResetSeatedLeft();
        LaunchSequence sequence(io, inventory);
        io.state.crank = 0.42;
        io.crank_target = kCrankFetchLeft;
        io.crank_ticks = 2;
        const int lock_before = io.lock_commands;
        sequence.Cancel();
        Check(!io.crank_log.empty() && Near(io.crank_log.back(), 0.42) && Near(io.crank_target, 0.42),
              "Cancel freezes crank at current angle even without prefetch held side");
        Check(io.lock_commands == lock_before, "Cancel does not call SetLock");
    }
    // 2. Fail() 在 prefetch_held_side_ == 0 且推杆运动中途（触发超时故障）冻结推杆目标，且不调用 SetLock。
    {
        FakeIo io;
        DartInventory inventory;
        inventory.ResetSeatedLeft();
        LaunchSequence sequence(io, inventory);
        Check(sequence.CommandFetchTest(), "start fetch test for Fail crank freeze");
        double t = 0;
        bool reached_crank = false;
        for (int i = 0; i < 400; ++i) {
            t += 0.01;
            sequence.Tick(t, true);
            if (!io.crank_log.empty() && Near(io.crank_target, kCrankFetchLeft)) {
                reached_crank = true;
                break;
            }
            io.Advance();
        }
        Check(reached_crank && !sequence.FetchHolding(),
              "fetch test reached crank descent before holding dart");
        io.state.crank = 0.37;
        io.crank_ticks = 2;
        io.blocked = true;
        const int lock_before = io.lock_commands;
        const std::size_t crank_calls_before = io.crank_log.size();
        sequence.Tick(t + kServoTimeout + kCrankSettleTime + 1.0, true);
        Check(sequence.Fault() == SafetyFault::Timeout, "stalled crank step triggers timeout fault");
        Check(io.crank_log.size() > crank_calls_before && Near(io.crank_log.back(), 0.37) &&
                  Near(io.crank_target, 0.37),
              "Fail freezes crank at current angle even without prefetch held side");
        Check(io.lock_commands == lock_before, "Fail does not call SetLock");
    }
    // 3. ServoRamp::SetTarget(ramp.Value()) 后 Done() 为真且后续 Step(dt) 输出不变。
    {
        ServoRamp ramp(kServoSpeed, 0.0);
        Check(ramp.SetTarget(1.0), "servo ramp accepts target");
        const double mid = ramp.Step(0.05);
        Check(!ramp.Done() && mid > 0.0 && mid < 1.0, "servo ramp is mid-motion");
        Check(ramp.SetTarget(ramp.Value()), "hold current target succeeds");
        Check(ramp.Done(), "servo ramp Done() is true immediately after holding current value");
        const double after1 = ramp.Step(0.01);
        const double after2 = ramp.Step(0.10);
        Check(Near(after1, mid) && Near(after2, mid),
              "servo ramp output stays unchanged after holding current value");
    }
}

void TestSemiAutoFullFlow() {
    // 1. ModeLogic: 自动模式拨轮正向保持 2 s 单拍触发 prepare_request，切模式清零，禁用自动不触发。
    {
        ModeLogic mode;
        RemoteInput remote;
        RefereeInput referee;
        remote.online = true;
        remote.right = Switch::Up;
        remote.left = Switch::Middle;
        remote.wheel = 1.0;
        int triggers = 0;
        for (int i = 0; i < 250; ++i) {
            if (mode.Update(remote, referee, 0.01).prepare_request) { ++triggers; }
        }
        Check(triggers == 1, "automatic wheel-up 2s emits prepare_request exactly once");

        // 负向拨轮在自动模式下不触发 prepare_request。
        remote.wheel = -1.0;
        bool neg_triggered = false;
        for (int i = 0; i < 250; ++i) {
            if (mode.Update(remote, referee, 0.01).prepare_request) { neg_triggered = true; }
        }
        Check(!neg_triggered, "automatic wheel-down does not emit prepare_request");

        // 从手动推住拨轮切到自动时重置计时，不能立刻触发。
        ModeLogic switched;
        remote.right = Switch::Middle;
        remote.wheel = 1.0;
        for (int i = 0; i < 190; ++i) { switched.Update(remote, referee, 0.01); }
        remote.right = Switch::Up;
        bool early = false;
        for (int i = 0; i < 190; ++i) {
            if (switched.Update(remote, referee, 0.01).prepare_request) { early = true; }
        }
        Check(!early, "switching from manual to automatic resets wheel timer for prepare_request");
        bool after_reset = false;
        for (int i = 0; i < 20; ++i) {
            if (switched.Update(remote, referee, 0.01).prepare_request) { after_reset = true; }
        }
        Check(after_reset, "prepare_request triggers after full 2s hold in automatic mode");

        // auto_enabled=false 时不进入自动模式也不触发 prepare_request。
        ModeLogic disabled(false);
        remote.right = Switch::Up;
        remote.wheel = 1.0;
        bool disabled_triggered = false;
        for (int i = 0; i < 250; ++i) {
            if (disabled.Update(remote, referee, 0.01).prepare_request) { disabled_triggered = true; }
        }
        Check(!disabled_triggered, "disabled automatic mode never emits prepare_request");
    }

    // 2. MatchFlow: prepare_request 未回零时按 Aim -> Slider 归零后放行 prepare_request；已回零直通；3c 阶段隔离。
    {
        MatchFlow flow;
        RemoteInput remote;
        remote.online = true;
        remote.right = Switch::Up;
        remote.left = Switch::Middle;
        RefereeInput referee;
        MatchMechanism mechanism;
        mechanism.motors_online = true;

        ModeCommand cmd;
        cmd.mode = Mode::Automatic;
        cmd.prepare_request = true;
        flow.Update(cmd, remote, referee, mechanism, false, 0.01);
        Check(cmd.auto_home_aim && !cmd.auto_home_slider && !cmd.prepare_request && !cmd.salvo,
              "prepare_request starts aim homing first when unhomed");

        mechanism.aim_homed = true;
        cmd = {};
        cmd.mode = Mode::Automatic;
        flow.Update(cmd, remote, referee, mechanism, false, 0.01);
        Check(cmd.auto_home_slider && !cmd.auto_home_aim && !cmd.prepare_request && !cmd.salvo,
              "prepare_request starts slider homing after aim is homed");

        mechanism.slider_homed = true;
        mechanism.all_homed = true;
        cmd = {};
        cmd.mode = Mode::Automatic;
        flow.Update(cmd, remote, referee, mechanism, false, 0.01);
        Check(cmd.prepare_request && !cmd.salvo && !cmd.auto_home_aim && !cmd.auto_home_slider,
              "prepare_request fires once all axes are homed without emitting salvo");

        // 已全部回零时直通。
        cmd = {};
        cmd.mode = Mode::Automatic;
        cmd.prepare_request = true;
        flow.Update(cmd, remote, referee, mechanism, false, 0.01);
        Check(cmd.prepare_request && !cmd.auto_home_aim && !cmd.auto_home_slider,
              "prepare_request passes through immediately when already homed");

        // 3c Preparing 阶段拒绝 prepare_request 并标记 cock_refused。
        RefereeInput prep;
        prep.online = true;
        prep.stage = Stage::Preparing;
        cmd = {};
        cmd.mode = Mode::Automatic;
        cmd.prepare_request = true;
        flow.Update(cmd, remote, prep, mechanism, true, 0.01);
        Check(!cmd.prepare_request && cmd.cock_refused,
              "prepare_request is refused during Preparing stage");

        // 3c InMatch 接管清零 prepare_request。
        RefereeInput in_match;
        in_match.online = true;
        in_match.stage = Stage::InMatch;
        in_match.stage_remaining = 120;
        cmd = {};
        cmd.mode = Mode::Automatic;
        cmd.prepare_request = true;
        flow.Update(cmd, remote, in_match, mechanism, true, 0.01);
        Check(cmd.match_override && !cmd.prepare_request,
              "InMatch takeover clears prepare_request");
    }

    // 3. LaunchSequence: 四发满装半自动全流程（一键上膛 -> 4 次手动发射+自动换弹上膛 -> 空闲无故障）。
    {
        FakeIo io;
        DartInventory inventory;
        inventory.ResetFull();
        LaunchSequence sequence(io, inventory);

        Check(sequence.CommandLoad(), "4-dart prepare CommandLoad accepted");
        RunSequence(sequence, io, 0.0);
        Check(!sequence.Busy() && sequence.Fault() == SafetyFault::None &&
                  io.state.latch_state == LatchState::Latched && inventory.Seated() &&
                  inventory.Remaining() == 4 && sequence.Shots() == 0 &&
                  Near(io.state.slider, kSliderPark),
              "prepare cocks dart 1 and stops ready at park without firing");

        for (int shot = 1; shot <= 4; ++shot) {
            Check(sequence.CommandFireAndReload(), "CommandFireAndReload accepted for shot");
            RunSequence(sequence, io, shot * 300.0);
            Check(!sequence.Busy() && sequence.Fault() == SafetyFault::None &&
                      sequence.Shots() == shot && inventory.Remaining() == 4 - shot,
                  "each fire-and-reload increments shots and decrements remaining cleanly");
            if (shot < 4) {
                Check(io.state.latch_state == LatchState::Latched && inventory.Seated() &&
                          !inventory.Held() && Near(io.state.slider, kSliderPark),
                      "after firing non-final dart, next dart is loaded, latched, and parked");
            } else {
                Check(!inventory.Seated() && !inventory.Held() && inventory.Remaining() == 0,
                      "after firing final dart, sequence finishes idle with no fault");
            }
        }
    }

    // 4. LaunchSequence: 两发配置与已锁住但未回位时的补回位、以及未上膛发射拦截。
    {
        FakeIo io;
        io.state.latch_state = LatchState::Latched;
        io.state.slider = kProbePosition;
        DartInventory inventory;
        inventory.ResetSeatedLeft();
        LaunchSequence sequence(io, inventory);

        Check(sequence.CommandLoad(), "CommandLoad accepted when latched but unparked");
        RunSequence(sequence, io, 0.0);
        Check(!sequence.Busy() && sequence.Fault() == SafetyFault::None &&
                  Near(io.state.slider, kSliderPark),
              "ExpandLoad parks slider when seated and latched but not at kSliderPark");

        Check(sequence.CommandFireAndReload(), "2-dart first fire-and-reload accepted");
        RunSequence(sequence, io, 300.0);
        Check(!sequence.Busy() && sequence.Fault() == SafetyFault::None &&
                  sequence.Shots() == 1 && inventory.Remaining() == 1 &&
                  inventory.Seated() && io.state.latch_state == LatchState::Latched,
              "2-dart first shot reloads left dart and stops ready");

        Check(sequence.CommandFireAndReload(), "2-dart second fire-and-reload accepted");
        RunSequence(sequence, io, 600.0);
        Check(!sequence.Busy() && sequence.Fault() == SafetyFault::None &&
                  sequence.Shots() == 2 && inventory.Remaining() == 0,
              "2-dart second shot finishes idle without NoDarts fault");

        // 未上膛时直接调用 CommandFireAndReload 被安全拦截。
        FakeIo unlatched_io;
        unlatched_io.state.latch_state = LatchState::Released;
        DartInventory inv2;
        inv2.ResetFull();
        LaunchSequence blocked(unlatched_io, inv2);
        Check(!blocked.CommandFireAndReload() && blocked.Fault() == SafetyFault::NotLatched,
              "CommandFireAndReload rejects unlatched launcher via FirePreparationBlocker");
    }
}

void TestFiveH() {
    // 1. 仅滑块回零 + latch=Unknown + 物理已锁住：独立探测判 Latched 回停靠位，随后可直接退膛。
    {
        FakeIo io;
        io.state.all_homed = false;
        io.state.slider_homed = true;
        io.state.latch_state = LatchState::Unknown;
        io.slider_current = 0;
        DartInventory inv;
        LaunchSequence seq(io, inv);
        Check(seq.CommandProbe() && seq.Probing() && !seq.Decocking() && !seq.Cocking(),
              "5h probe accepts unknown latch with slider_homed only");
        int tick = 0;
        for (; tick < 2000 && seq.Busy(); ++tick) {
            io.Advance();
            seq.Tick(tick * 0.01, true);
        }
        Check(!seq.Busy() && !seq.Probing() && seq.Fault() == SafetyFault::None &&
                  io.state.latch_state == LatchState::Latched && Near(io.state.slider, kSliderPark),
              "5h probe latched returns to park without all_homed");

        Check(seq.CommandDecock() && seq.Decocking() && !seq.Probing(),
              "5h decock accepts latched state with slider_homed only");
        for (int i = 0; i < 2000 && seq.Busy(); ++i, ++tick) {
            io.Advance();
            seq.Tick(tick * 0.01, true);
        }
        Check(!seq.Busy() && !seq.Decocking() && seq.Fault() == SafetyFault::None &&
                  io.state.latch_state == LatchState::Released && Near(io.state.slider, kSliderPark),
              "5h decock completes to released and parked without all_homed");
    }

    // 2. 仅滑块回零 + latch=Unknown + 物理未锁住：独立探测判 Released 后开爪并慢速回升停靠位，绝不自动上膛。
    {
        FakeIo io;
        io.state.all_homed = false;
        io.state.slider_homed = true;
        io.state.latch_state = LatchState::Unknown;
        io.slider_current = kLatchCheckCurrent + 1;
        DartInventory inv;
        LaunchSequence seq(io, inv);
        Check(seq.CommandProbe() && seq.Probing(), "5h released probe accepts");
        bool saw_open = false;
        bool saw_slow_rise = false;
        bool saw_close_or_press = false;
        for (int tick = 0; tick < 4000 && seq.Busy(); ++tick) {
            io.Advance();
            seq.Tick(tick * 0.01, true);
            if (io.lock_commands > 0 && Near(io.lock_target, kLockOpen)) { saw_open = true; }
            if (Near(io.slider_target, kSliderPark) && Near(io.slider_speed, kLoadRiseSpeed)) {
                saw_slow_rise = true;
            }
            if ((io.lock_commands > 0 && Near(io.lock_target, kLockClosed)) ||
                io.slider_target < kProbePosition - 1e-6) {
                saw_close_or_press = true;
            }
        }
        Check(!seq.Busy() && !seq.Probing() && seq.Fault() == SafetyFault::None &&
                  io.state.latch_state == LatchState::Released && Near(io.state.slider, kSliderPark) &&
                  saw_open && saw_slow_rise && !saw_close_or_press,
              "5h released probe opens lock and rises slowly to park without cocking");
    }

    // 3. slider_homed=false 时入口直接拒绝不入队；运行中途丢 slider_homed 报 NotHomed。
    {
        FakeIo io;
        io.state.all_homed = false;
        io.state.slider_homed = false;
        io.state.latch_state = LatchState::Unknown;
        DartInventory inv;
        LaunchSequence seq(io, inv);
        Check(!seq.CommandProbe() && !seq.Busy() && seq.Fault() == SafetyFault::None,
              "5h probe rejected when slider not homed");
        io.state.latch_state = LatchState::Latched;
        Check(!seq.CommandDecock() && !seq.Busy() && seq.Fault() == SafetyFault::None,
              "5h decock rejected when slider not homed");

        // 运行中途丢失 slider_homed：独立探测
        io.state.slider_homed = true;
        io.state.latch_state = LatchState::Unknown;
        Check(seq.CommandProbe(), "5h mid-probe drop accepts");
        seq.Tick(0.01, true);
        io.state.slider_homed = false;
        seq.Tick(0.02, true);
        Check(seq.Fault() == SafetyFault::NotHomed && !seq.Probing(),
              "5h probe faults NotHomed if slider loses homing mid-run");

        // 运行中途丢失 slider_homed：退膛
        seq.Reset();
        io.state.slider_homed = true;
        io.state.latch_state = LatchState::Latched;
        Check(seq.CommandDecock(), "5h mid-decock drop accepts");
        seq.Tick(0.03, true);
        io.state.slider_homed = false;
        seq.Tick(0.04, true);
        Check(seq.Fault() == SafetyFault::NotHomed && !seq.Decocking(),
              "5h decock faults NotHomed if slider loses homing mid-run");
    }

    // 4. all_homed=false 且 slider_homed=true 时仍禁止上膛与发射。
    {
        FakeIo io;
        io.state.all_homed = false;
        io.state.slider_homed = true;
        io.state.latch_state = LatchState::Released;
        DartInventory inv;
        LaunchSequence seq(io, inv);
        Check(seq.CommandCock(), "5h cock queues for Tick check");
        seq.Tick(0.01, true);
        Check(seq.Fault() == SafetyFault::NotHomed, "5h cock still requires all_homed");

        seq.Reset();
        io.state.latch_state = LatchState::Latched;
        io.state.seated = true;
        Check(!seq.CommandFire() && seq.Fault() == SafetyFault::NotHomed,
              "5h fire still requires all_homed");
    }

    // 5. 独立探测中途取消：清 probing_ 且保持 SliderMustHold。
    {
        FakeIo io;
        io.state.all_homed = false;
        io.state.slider_homed = true;
        io.state.latch_state = LatchState::Unknown;
        DartInventory inv;
        LaunchSequence seq(io, inv);
        Check(seq.CommandProbe() && seq.Probing(), "5h cancel probe accepts");
        seq.Tick(0.01, true);
        io.state.slider = kProbePosition;
        seq.Cancel();
        Check(!seq.Busy() && !seq.Probing() && io.hold_requested,
              "5h probe cancel clears probing and preserves SliderMustHold");
    }
}

// 5j：按 launcher_hw.cpp 的门控分支驱动 sequence，验证 3c 比赛四发闭环。
// auto_cock 在发射座有镖时走 CommandCock，发射座空且有余镖时走 CommandLoad；
// 比赛中 fire 固定走 CommandSalvo(1)。
struct FiveJMatchRig {
    FiveJMatchRig() : sequence(io, inventory), mode(true) {
        inventory.ResetFull();
        referee.online = true;
    }
    void Step() {
        io.Advance();
        io.state.remote_online = remote.online;
        io.state.competition = true;
        io.state.referee_online = referee.online;
        io.state.gate_open = referee.gate_open;
        io.state.remote_required = !MatchFlow::RemoteOptional(true, referee);
        io.state.launch_allowed = MatchFlow::LaunchAllowed(true, referee);
        MatchMechanism mechanism;
        mechanism.slider_homed = io.state.slider_homed;
        mechanism.aim_homed = true;
        mechanism.all_homed = io.state.all_homed;
        mechanism.motors_online = io.state.motors_online;
        mechanism.busy = sequence.Busy();
        mechanism.decocking = sequence.Decocking();
        mechanism.cocking = sequence.Cocking();
        mechanism.seated = inventory.Seated();
        mechanism.latch = io.state.latch_state;
        mechanism.fault = sequence.Fault();
        mechanism.darts = inventory.Remaining();
        ModeCommand command = mode.Update(remote, referee, 0.01);
        flow.Update(command, remote, referee, mechanism, true, 0.01);
        if ((command.fault_reset || command.auto_reset) && sequence.Fault() != SafetyFault::None) {
            sequence.Reset();
            ++resets;
        }
        if (command.stop_sequence && sequence.Busy()) { sequence.Cancel(); }
        if (sequence.Fault() == SafetyFault::None) {
            if (command.auto_cock && !sequence.Busy()) {
                if (!inventory.Seated()) {
                    if (inventory.Remaining() > 0) {
                        if (sequence.CommandLoad()) { ++load_requests; }
                    }
                } else {
                    ++cock_requests;
                    sequence.CommandCock();
                }
            }
            if (command.auto_decock && !sequence.Busy()) { sequence.CommandDecock(); }
            if (command.fire && !sequence.Busy() && io.state.launch_allowed && command.match_override) {
                ++fire_requests;
                sequence.CommandSalvo(1);
            }
        }
        if (sequence.Busy()) { sequence.Tick(now, command.mode != Mode::Powerless); }
        now += 0.01;
    }
    void Run(int ticks) {
        for (int tick = 0; tick < ticks; ++tick) { Step(); }
    }
    FakeIo io;
    DartInventory inventory;
    LaunchSequence sequence;
    ModeLogic mode;
    MatchFlow flow;
    RemoteInput remote = MatchRemote(true, Switch::Middle);
    RefereeInput referee;
    double now = 0;
    int cock_requests = 0, load_requests = 0, fire_requests = 0, resets = 0;
};

void TestFiveJ() {
    // 记录每一步进入时的步骤名，用于核对 ExpandLoad 取镖后的摆臂落点。
    const auto run_capture = [](LaunchSequence &seq, FakeIo &io, double start,
                                std::vector<std::string> *labels) {
        std::uint32_t revision = seq.Revision();
        for (int i = 0; i < 20000 && seq.Busy(); ++i) {
            io.Advance();
            seq.Tick(start + i * 0.01);
            if (labels != nullptr && seq.Revision() != revision) {
                revision = seq.Revision();
                labels->emplace_back(seq.StepName());
            }
        }
    };

    // 1. 慢摆臂 4.0 s（3 s < t < 6 s）：四发半自动与四发全自动都应在 kFetchArmTimeout 内完成。
    {
        FakeIo io;
        io.arm_move_ticks = 400;
        DartInventory inventory;
        inventory.ResetFull();
        LaunchSequence sequence(io, inventory);
        std::vector<std::string> labels;
        Check(sequence.CommandLoad(), "5j slow-arm prepare CommandLoad accepted");
        run_capture(sequence, io, 0.0, &labels);
        Check(!sequence.Busy() && sequence.Fault() == SafetyFault::None && inventory.Seated() &&
                  inventory.Remaining() == 4,
              "5j slow-arm prepare completes within kFetchArmTimeout");
        for (int shot = 1; shot <= 4; ++shot) {
            Check(sequence.CommandFireAndReload(), "5j slow-arm fire-and-reload accepted");
            run_capture(sequence, io, shot * 600.0, &labels);
            Check(!sequence.Busy() && sequence.Fault() == SafetyFault::None && sequence.Shots() == shot &&
                      inventory.Remaining() == 4 - shot,
                  "5j slow-arm 4-dart semi-auto completes each shot without timeout");
        }
        Check(sequence.Shots() == 4 && inventory.Remaining() == 0,
              "5j slow-arm semi-auto fires all four darts");
        const bool fetched_to_seat =
            std::find(labels.begin(), labels.end(), "取镖：摆回 +2.2°") != labels.end();
        const bool returned_to_zero =
            std::find(labels.begin(), labels.end(), "取镖：摆回 0°") != labels.end();
        Check(fetched_to_seat && !returned_to_zero,
              "5j ExpandLoad fetch parks the arm directly at +2.5 deg");
    }
    {
        FakeIo io;
        io.arm_move_ticks = 400;
        DartInventory inventory;
        inventory.ResetFull();
        LaunchSequence sequence(io, inventory);
        Check(sequence.CommandSalvo(4), "5j slow-arm 4-dart salvo accepted");
        run_capture(sequence, io, 0.0, nullptr);
        Check(!sequence.Busy() && sequence.Fault() == SafetyFault::None && sequence.Shots() == 4 &&
                  inventory.Remaining() == 0,
              "5j slow-arm 4-dart salvo completes within kFetchArmTimeout");
    }
    // 摆臂超过 kFetchArmTimeout（这里 6.5 s）才报超时，并留存失败步骤名；摆臂步骤进行 4.4 s 时（> 3 s）不误超时。
    {
        FakeIo io;
        io.arm_move_ticks = 650;
        DartInventory inventory;
        inventory.ResetFull();
        inventory.Fire();
        LaunchSequence sequence(io, inventory);
        Check(sequence.CommandLoad(), "5j over-timeout load accepted");
        bool not_early = false;
        for (int i = 0; i < 20000 && sequence.Busy(); ++i) {
            io.Advance();
            sequence.Tick(i * 0.01);
            if (i == 500) {
                not_early = sequence.Fault() == SafetyFault::None &&
                    std::string(sequence.StepName()) == "装填：摆臂回 +2.2°";
            }
        }
        Check(not_early, "5j arm move still running after 3 s is not timed out");
        Check(!sequence.Busy() && sequence.Fault() == SafetyFault::Timeout &&
                  std::string(sequence.StepName()) == "步骤超时" &&
                  std::string(sequence.FaultStep()) == "装填：摆臂回 +2.2°",
              "5j arm move over kFetchArmTimeout faults Timeout and keeps failing step name");
    }

    // 2. 取镖途中摆臂卡死：> kFetchArmTimeout 报 Timeout，StepName 显示故障原因，FaultStep 留存原步骤。
    {
        FakeIo io;
        DartInventory inventory;
        inventory.ResetFull();
        LaunchSequence sequence(io, inventory);
        Check(sequence.CommandFireAndReload(), "5j faultstep first shot accepted");
        RunSequence(sequence, io, 0.0);
        Check(!sequence.Busy() && sequence.Fault() == SafetyFault::None && sequence.Shots() == 1 &&
                  inventory.Seated() && inventory.Remaining() == 3,
              "5j faultstep first shot reloads the magnet dart");
        io.arm_blocked = true;
        Check(sequence.CommandFireAndReload(), "5j faultstep second shot accepted");
        RunSequence(sequence, io, 300.0);
        Check(!sequence.Busy() && sequence.Fault() == SafetyFault::Timeout &&
                  std::string(sequence.StepName()) == "步骤超时" &&
                  std::string(sequence.FaultStep()) == "取镖：摆到右侧镖座",
              "5j timeout keeps the failing fetch step while StepName shows the fault reason");
        sequence.Reset();
        Check(sequence.Fault() == SafetyFault::None && std::string(sequence.FaultStep()) == "无",
              "5j Reset restores FaultStep to 无");
    }

    // 3. BuzzerPattern 状态机：激活立刻响 on_ms，再停 off_ms 循环；清除立刻停；非法输入安全回落。
    {
        BuzzerPattern pattern;
        Check(Near(pattern.Frequency(), 1500) && Near(pattern.DutyCycle(), 0.005) && !pattern.On(),
              "5j buzzer defaults to 1500 Hz 0.5% duty and silent");
        Check(!pattern.Step(0.0), "5j inactive buzzer stays off");
        pattern.SetActive(true, 10.0);
        Check(pattern.On() && pattern.Step(10.0), "5j fault activation turns buzzer on immediately");
        Check(pattern.Step(10.18), "5j buzzer stays on before on_ms elapses");
        Check(!pattern.Step(10.22), "5j buzzer stops after on_ms");
        Check(!pattern.Step(10.48), "5j buzzer stays off through off_ms");
        Check(pattern.Step(10.52), "5j buzzer starts the next on phase after on_ms plus off_ms");
        Check(pattern.Step(12.52), "5j buzzer repeats every period");
        pattern.SetActive(true, 12.22);
        Check(!pattern.Step(12.22) && !pattern.Step(12.24),
              "5j repeated SetActive(true) keeps the running phase");
        pattern.SetActive(false, 12.26);
        Check(!pattern.On() && !pattern.Step(12.26) && !pattern.Step(13.0),
              "5j clearing the fault stops the buzzer immediately");

        BuzzerPattern custom(2000, 100, 100);
        Check(Near(custom.Frequency(), 2000), "5j custom frequency is kept");
        custom.SetActive(true, 0.0);
        Check(custom.Step(0.0) && custom.Step(0.09) && !custom.Step(0.11) && custom.Step(0.21),
              "5j custom on/off times are honored");
        custom.SetPattern(2000, 100, 100);
        Check(custom.Step(1.0) && !custom.Step(1.11) && custom.Step(1.21),
              "5j SetPattern restarts the on phase with the new timing");

        BuzzerPattern bad(kNan, -1, kNan);
        Check(Near(bad.Frequency(), 1500), "5j invalid frequency falls back to 1500 Hz");
        bad.SetActive(true, 1.0);
        Check(bad.Step(1.0) && bad.Step(kNan) && !bad.Step(1.21),
              "5j invalid time keeps the current output while the pattern runs");
        Check(bad.Step(0.5), "5j time going backwards restarts the on phase");
    }

    // 4. reset_inventory 手势与隔离：自动档拨轮负向 2 s 单拍，长按不重复，切模式清零，禁用不触发；
    //    MatchFlow::Takeover 与 AutoHomeStart 等待归零期间清零。
    {
        ModeLogic mode;
        RemoteInput remote;
        RefereeInput referee;
        remote.online = true;
        remote.right = Switch::Up;
        remote.left = Switch::Middle;
        remote.wheel = -1.0;
        int resets = 0, prepares = 0;
        for (int i = 0; i < 250; ++i) {
            const ModeCommand c = mode.Update(remote, referee, 0.01);
            if (c.reset_inventory) { ++resets; }
            if (c.prepare_request) { ++prepares; }
        }
        Check(resets == 1 && prepares == 0,
              "5j automatic wheel-down 2s emits reset_inventory once without prepare_request");
        for (int i = 0; i < 250; ++i) {
            if (mode.Update(remote, referee, 0.01).reset_inventory) { ++resets; }
        }
        Check(resets == 1, "5j holding wheel down does not repeat reset_inventory");

        ModeLogic switched;
        remote.right = Switch::Middle;
        remote.wheel = -1.0;
        for (int i = 0; i < 190; ++i) { switched.Update(remote, referee, 0.01); }
        remote.right = Switch::Up;
        bool early = false;
        for (int i = 0; i < 190; ++i) {
            if (switched.Update(remote, referee, 0.01).reset_inventory) { early = true; }
        }
        Check(!early, "5j switching from manual to automatic resets the wheel timer for reset_inventory");
        bool after = false;
        for (int i = 0; i < 20; ++i) {
            if (switched.Update(remote, referee, 0.01).reset_inventory) { after = true; }
        }
        Check(after, "5j reset_inventory triggers after a full 2s hold in automatic mode");

        ModeLogic disabled(false);
        remote.right = Switch::Up;
        remote.wheel = -1.0;
        bool disabled_triggered = false;
        for (int i = 0; i < 250; ++i) {
            if (disabled.Update(remote, referee, 0.01).reset_inventory) { disabled_triggered = true; }
        }
        Check(!disabled_triggered, "5j disabled automatic mode never emits reset_inventory");
    }
    {
        // MatchFlow::Takeover（比赛中接管）和结算退膛接管都清零 reset_inventory。
        MatchMechanism mech = ReadyMechanism();
        MatchFlow flow;
        ModeCommand cmd;
        cmd.mode = Mode::Automatic;
        cmd.reset_inventory = true;
        flow.Update(cmd, MatchRemote(true, Switch::Middle), MatchReferee(Stage::InMatch, 300), mech, true, 0.01);
        Check(cmd.match_override && !cmd.reset_inventory, "5j InMatch takeover clears reset_inventory");

        MatchMechanism cocked = ReadyMechanism();
        cocked.latch = LatchState::Latched;
        MatchFlow settlement;
        ModeCommand c2;
        c2.mode = Mode::Automatic;
        c2.reset_inventory = true;
        settlement.Update(c2, MatchRemote(false), MatchReferee(Stage::Settlement), cocked, true, 0.01);
        Check(c2.match_override && !c2.reset_inventory,
              "5j Settlement takeover clears reset_inventory");

        // AutoHomeStart 等待归零期间清零 reset_inventory。
        MatchFlow home;
        MatchMechanism lost = ReadyMechanism();
        lost.aim_homed = false;
        lost.slider_homed = false;
        lost.all_homed = false;
        ModeCommand start;
        start.mode = Mode::Automatic;
        start.salvo = true;
        start.reset_inventory = true;
        home.Update(start, MatchRemote(true, Switch::Middle), MatchReferee(Stage::NotStarted), lost, false, 0.01);
        Check(start.auto_home_aim && !start.salvo && !start.reset_inventory,
              "5j auto-home Idle branch starts aim homing and clears reset_inventory");
        ModeCommand during;
        during.mode = Mode::Automatic;
        during.reset_inventory = true;
        home.Update(during, MatchRemote(true, Switch::Middle), MatchReferee(Stage::NotStarted), lost, false, 0.01);
        Check(!during.reset_inventory, "5j AutoHomeStart clears reset_inventory while homing is pending");

        // 空闲且已回零时 AutoHomeStart 不吞掉 reset_inventory，留给适配层执行。
        MatchFlow idle_flow;
        MatchMechanism ready = ReadyMechanism();
        ModeCommand idle_cmd;
        idle_cmd.mode = Mode::Automatic;
        idle_cmd.reset_inventory = true;
        idle_flow.Update(idle_cmd, MatchRemote(true, Switch::Middle), MatchReferee(Stage::NotStarted), ready, false, 0.01);
        Check(idle_cmd.reset_inventory, "5j idle AutoHomeStart leaves reset_inventory for the adapter");
    }

    // 5. 3c 比赛 4 发闭环：ResetFull 起步，auto_cock 在发射座空时调 CommandLoad，闸门开启后依次发射
    //    4 发直至库存归零且无故障、无自动复位。
    {
        FiveJMatchRig rig;
        rig.io.state.latch_state = LatchState::Released;
        rig.io.state.slider = kCockPosition;
        rig.referee.stage = Stage::Preparing;
        rig.referee.stage_remaining = 300;
        rig.remote.online = false;
        rig.Run(200);
        Check(rig.sequence.Fault() == SafetyFault::None && rig.fire_requests == 0 && rig.cock_requests == 0,
              "5j match rig stays idle during preparation");
        rig.referee.stage = Stage::InMatch;
        rig.Run(4000);
        Check(!rig.sequence.Busy() && rig.sequence.Fault() == SafetyFault::None && rig.cock_requests == 1 &&
                  rig.io.state.latch_state == LatchState::Latched && rig.inventory.Seated() &&
                  rig.inventory.Remaining() == 4 && rig.fire_requests == 0,
              "5j match start cocks the seated dart and waits for the gate");
        rig.referee.gate_open = true;
        rig.Run(120000);
        Check(!rig.sequence.Busy() && rig.sequence.Fault() == SafetyFault::None && rig.sequence.Shots() == 4 &&
                  rig.inventory.Remaining() == 0 && rig.fire_requests == 4 && rig.load_requests == 3 &&
                  rig.cock_requests == 1 && rig.resets == 0,
              "5j match InMatch fires all four darts through auto_cock CommandLoad and salvo(1)");
    }

    // 6. ClearReloadState：连发在 PrefetchGrip 之后故障中止（prefetch_held_side_ 残留），
    //    Reset + ResetFull + ClearReloadState 后再跑四发半自动正常，不误触发 LiftPrefetch。
    {
        FakeIo io;
        DartInventory inventory;
        inventory.ResetFull();
        LaunchSequence sequence(io, inventory);
        Check(sequence.CommandSalvo(4), "5j clear-reload-state salvo accepted");
        double time = 0;
        bool reached_grip = false;
        for (int tick = 0; tick < 20000 && sequence.Busy() && !reached_grip; ++tick) {
            io.Advance();
            time = tick * 0.01;
            sequence.Tick(time);
            if (std::string(sequence.StepName()) == "取镖：等磁铁吸稳") { reached_grip = true; }
        }
        Check(reached_grip && inventory.Held(), "5j salvo reaches PrefetchGrip holding a dart");
        io.state.remote_online = false;
        sequence.Tick(time + 0.01);
        Check(sequence.Fault() == SafetyFault::RemoteOffline && !sequence.Busy(),
              "5j salvo aborts after PrefetchGrip with the prefetch side still recorded");
        sequence.Reset();
        io.state.remote_online = true;
        inventory.ResetFull();
        sequence.ClearReloadState();

        std::vector<std::string> labels;
        Check(sequence.CommandLoad(), "5j post-reset prepare CommandLoad accepted");
        run_capture(sequence, io, 0.0, &labels);
        for (int shot = 1; shot <= 4; ++shot) {
            Check(sequence.CommandFireAndReload(), "5j post-reset fire-and-reload accepted");
            run_capture(sequence, io, shot * 600.0, &labels);
            Check(!sequence.Busy() && sequence.Fault() == SafetyFault::None && sequence.Shots() == shot &&
                      inventory.Remaining() == 4 - shot,
                  "5j post-reset 4-dart semi-auto completes each shot");
        }
        const bool stale_standby =
            std::find(labels.begin(), labels.end(), "取镖：摆到待命位") != labels.end();
        Check(sequence.Shots() == 4 && inventory.Remaining() == 0 && !stale_standby,
              "5j ClearReloadState prevents a stale LiftPrefetch after ResetFull");
    }

    // 7. 3c 比赛四发闭环中途 Timeout + 遥控离线：MatchFlow::Recover() 自动复位后继续打完全部 4 发。
    {
        FiveJMatchRig rig;
        rig.io.state.latch_state = LatchState::Released;
        rig.io.state.slider = kCockPosition;
        rig.referee.stage = Stage::InMatch;
        rig.referee.stage_remaining = 300;
        rig.remote.online = false;
        rig.Run(4000);
        Check(!rig.sequence.Busy() && rig.sequence.Fault() == SafetyFault::None && rig.cock_requests == 1 &&
                  rig.sequence.Shots() == 0,
              "5j recover rig cocks the seated dart before the gate opens");
        rig.referee.gate_open = true;
        int ticks = 0;
        for (; ticks < 20000 && rig.sequence.Shots() < 1; ++ticks) { rig.Step(); }
        Check(rig.sequence.Shots() == 1 && !rig.sequence.Busy() && rig.sequence.Fault() == SafetyFault::None,
              "5j recover rig completes the first shot");
        rig.io.arm_blocked = true;
        bool saw_timeout = false;
        for (; ticks < 40000 && !saw_timeout; ++ticks) {
            rig.Step();
            if (rig.sequence.Fault() == SafetyFault::Timeout) {
                saw_timeout = true;
                rig.io.arm_blocked = false;
            }
        }
        Check(saw_timeout && rig.sequence.Fault() == SafetyFault::Timeout &&
                  std::string(rig.sequence.FaultStep()) == "装填：摆臂回 +2.2°",
              "5j injected blocked arm times out during the second auto reload");
        rig.Run(90000);
        Check(!rig.sequence.Busy() && rig.sequence.Fault() == SafetyFault::None &&
                  rig.sequence.Shots() == 3 && rig.inventory.Remaining() == 0 && rig.resets == 1 &&
                  rig.fire_requests == 4 && rig.cock_requests == 1 && rig.load_requests == 4,
              "5j MatchFlow Recover auto-resets the Timeout with remote offline and finishes all darts");
    }

    // 8. Latched && !seated && darts>0 的既有语义不破坏：InMatch 不发射也不再空上膛。
    {
        MatchMechanism stuck = ReadyMechanism();
        stuck.latch = LatchState::Latched;
        stuck.seated = false;
        stuck.darts = 3;
        MatchFlow flow;
        bool requested = false;
        for (int tick = 0; tick < 100; ++tick) {
            ModeCommand c;
            flow.Update(c, MatchRemote(false), MatchReferee(Stage::InMatch, 300, true), stuck, true, 0.01);
            requested = requested || c.fire || c.auto_cock || c.auto_decock || c.auto_reset;
        }
        Check(!requested, "5j Latched with empty seat keeps the existing no-shot semantics");
    }

    // 9. 空余镖与 CommandLoad 的 Cocking() 保护。
    {
        FakeIo io;
        DartInventory inventory;
        inventory.ResetFull();
        LaunchSequence sequence(io, inventory);
        Check(sequence.CommandSalvo(4), "5j empty-check salvo accepted");
        RunSequence(sequence, io, 0.0);
        Check(!sequence.Busy() && sequence.Fault() == SafetyFault::None && inventory.Remaining() == 0,
              "5j empty-check salvo empties inventory");
        Check(!sequence.CommandSalvo(0) && !sequence.CommandSalvo(inventory.Remaining()) &&
                  sequence.Fault() == SafetyFault::None && !sequence.Busy(),
              "5j CommandSalvo rejects zero or empty inventory without fault");
    }
    {
        FakeIo io;
        DartInventory inventory;
        LaunchSequence sequence(io, inventory);
        Check(sequence.CommandLoad() && sequence.Busy() && sequence.Cocking() && !sequence.Decocking(),
              "5j CommandLoad marks the sequence as cocking for Settlement protection");
    }
}

void TestFiveK() {
    using Raw = std::array<std::uint8_t, kVisionFrameSize>;
    const Raw ex1{{0xA5, 0x01, 0xC2, 0xB8, 0x32, 0x3D, 0x01, 0x00,
                   0x00, 0x12, 0x34, 0x56, 0x64, 0x00, 0x9A, 0x8A}};
    const Raw ex1_literal{{0xA5, 0x01, 0x5F, 0xB5, 0x32, 0x3D, 0x01, 0x00,
                           0x00, 0x12, 0x34, 0x56, 0x64, 0x00, 0x8F, 0x74}};
    const Raw ex2{{0xA5, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                   0x00, 0x12, 0x34, 0x56, 0x00, 0x00, 0x58, 0x87}};

    // 1. 修订版示例 1/2 与字面 0.04363f 版本：精确解码 + 编码往返字节一致。
    {
        VisionFrame f{};
        Check(DecodeVisionFrame(ex1, f), "5k vision example 1 exact 2.5deg decodes");
        Check(f.state == 1 && std::fabs(f.yaw_rad - 0.04363323f) < 1e-7f &&
                  f.direction == VisionDirection::Left && f.distance_mode == VisionDistanceMode::Normal &&
                  f.timestamp_ms == 0x56341200u && f.t_offset_ms == 100,
              "5k vision example 1 fields match revised doc");
        Check(EncodeVisionFrame(f) == ex1, "5k vision example 1 encode roundtrip");
        VisionFrame f_lit{};
        Check(DecodeVisionFrame(ex1_literal, f_lit) && std::fabs(f_lit.yaw_rad - 0.04363f) < 1e-7f &&
                  f_lit.state == 1 && f_lit.direction == VisionDirection::Left &&
                  EncodeVisionFrame(f_lit) == ex1_literal,
              "5k vision literal 0.04363f example decodes and roundtrips");
        VisionFrame f2{};
        Check(DecodeVisionFrame(ex2, f2) && f2.state == 0 && f2.yaw_rad == 0.0f &&
                  f2.direction == VisionDirection::Center && f2.distance_mode == VisionDistanceMode::Normal &&
                  f2.timestamp_ms == 0x56341200u && f2.t_offset_ms == 0 &&
                  EncodeVisionFrame(f2) == ex2,
              "5k vision example 2 no-target decodes and roundtrips");
    }

    // 2. 坏帧头/坏 CRC/NaN/Inf/越界字段全部拒收且不改写 out。
    {
        const VisionFrame sentinel{9, 1.5f, VisionDirection::Left, VisionDistanceMode::Far, 42, 7};
        const auto reject = [&](const Raw &raw, const char *label) {
            VisionFrame out = sentinel;
            Check(!DecodeVisionFrame(raw, out), label);
            Check(out.state == 9 && out.yaw_rad == 1.5f && out.direction == VisionDirection::Left &&
                      out.distance_mode == VisionDistanceMode::Far && out.timestamp_ms == 42 &&
                      out.t_offset_ms == 7,
                  "5k rejected vision frame leaves output untouched");
        };
        Raw bad = ex1;
        bad[0] = 0xA4;
        reject(bad, "5k vision rejects bad header");
        bad = ex1;
        bad[15] ^= 0x01;
        reject(bad, "5k vision rejects bad crc");
        bad = ex1;
        bad[1] = 2;
        bad[14] = static_cast<std::uint8_t>(ModbusCrc16(bad.data(), 14) & 0xFFu);
        bad[15] = static_cast<std::uint8_t>((ModbusCrc16(bad.data(), 14) >> 8) & 0xFFu);
        reject(bad, "5k vision rejects state=2");
        bad = ex1;
        bad[6] = 3;
        bad[14] = static_cast<std::uint8_t>(ModbusCrc16(bad.data(), 14) & 0xFFu);
        bad[15] = static_cast<std::uint8_t>((ModbusCrc16(bad.data(), 14) >> 8) & 0xFFu);
        reject(bad, "5k vision rejects direction=3");
        bad = ex1;
        bad[7] = 3;
        bad[14] = static_cast<std::uint8_t>(ModbusCrc16(bad.data(), 14) & 0xFFu);
        bad[15] = static_cast<std::uint8_t>((ModbusCrc16(bad.data(), 14) >> 8) & 0xFFu);
        reject(bad, "5k vision rejects distance_mode=3");
        const auto encode_bad_yaw = [](float yaw) {
            VisionFrame f{};
            f.state = 1;
            f.yaw_rad = yaw;
            f.direction = VisionDirection::Left;
            return EncodeVisionFrame(f);
        };
        reject(encode_bad_yaw(std::numeric_limits<float>::quiet_NaN()), "5k vision rejects NaN yaw");
        reject(encode_bad_yaw(std::numeric_limits<float>::infinity()), "5k vision rejects +Inf yaw");
        reject(encode_bad_yaw(-std::numeric_limits<float>::infinity()), "5k vision rejects -Inf yaw");
        reject(encode_bad_yaw(3.5f), "5k vision rejects yaw=+3.5");
        reject(encode_bad_yaw(-3.5f), "5k vision rejects yaw=-3.5");
        VisionFrame edge{};
        Check(DecodeVisionFrame(encode_bad_yaw(3.14159265f), edge) &&
                  std::fabs(edge.yaw_rad - 3.14159265f) < 1e-5f,
              "5k vision accepts yaw at +/-pi boundary");
    }

    // 3. VisionTracker：离线窗口、毫秒回绕、非法帧不续命、符号矛盾诊断。
    {
        VisionTracker tracker;
        VisionSnapshot s = tracker.Snapshot(1000);
        Check(!s.online && !s.ever_seen && !s.has_target && s.age_ms == 0xFFFFu && s.rx_ok == 0 &&
                  s.rx_invalid == 0,
              "5k tracker starts offline without ever_seen");
        Check(tracker.OnRawFrame(ex1, 1000), "5k tracker accepts valid frame");
        s = tracker.Snapshot(1000);
        Check(s.online && s.ever_seen && s.has_target && s.age_ms == 0 && s.rx_ok == 1 &&
                  s.frame.state == 1 && s.frame.timestamp_ms == 0x56341200u && !s.dir_sign_mismatch,
              "5k tracker snapshots valid frame at age 0");
        s = tracker.Snapshot(1200);
        Check(s.online && s.has_target && s.age_ms == 200, "5k tracker stays online at exactly 200 ms");
        s = tracker.Snapshot(1201);
        Check(!s.online && !s.has_target && s.ever_seen && s.age_ms == 201,
              "5k tracker goes offline at 201 ms");
        VisionTracker wrap;
        Check(wrap.OnRawFrame(ex1, 0xFFFFFF9Cu), "5k tracker accepts frame before ms wrap");
        s = wrap.Snapshot(0x10u);
        Check(s.online && s.has_target && s.age_ms == 0x74u,
              "5k tracker handles 32-bit ms wrap (0xFFFFFF9C -> 0x10 = 116 ms)");
        s = wrap.Snapshot(0xFFFFFF9Cu + 201u);
        Check(!s.online && s.age_ms == 201, "5k tracker wraps cleanly through timeout");
        VisionTracker stale;
        Check(stale.OnRawFrame(ex1, 1000), "5k tracker valid frame before invalid");
        Raw bad = ex1;
        bad[15] ^= 0xFFu;
        Check(!stale.OnRawFrame(bad, 1100), "5k tracker rejects bad crc");
        s = stale.Snapshot(1201);
        Check(!s.online && s.age_ms == 201 && s.rx_ok == 1 && s.rx_invalid == 1,
              "5k invalid frame counts rx_invalid without refreshing online age");
        Raw bad_state = ex1;
        bad_state[1] = 2;
        const std::uint16_t bad_state_crc = ModbusCrc16(bad_state.data(), 14);
        bad_state[14] = static_cast<std::uint8_t>(bad_state_crc & 0xFFu);
        bad_state[15] = static_cast<std::uint8_t>((bad_state_crc >> 8) & 0xFFu);
        Check(!stale.OnRawFrame(bad_state, 1300) && stale.Snapshot(1300).rx_invalid == 2,
              "5k tracker counts field-invalid frame as rx_invalid");
        VisionTracker sat;
        Check(sat.OnRawFrame(ex1, 0), "5k tracker accepts frame at t=0");
        s = sat.Snapshot(70000);
        Check(!s.online && s.age_ms == 0xFFFFu, "5k tracker age saturates for large elapsed");
    }
    {
        const auto snap_for = [&](std::uint8_t state, float yaw, VisionDirection dir) {
            const Raw raw = EncodeVisionFrame(VisionFrame{state, yaw, dir});
            VisionTracker t;
            t.OnRawFrame(raw, 500);
            return t.Snapshot(500);
        };
        Check(snap_for(1, 0.1f, VisionDirection::Right).dir_sign_mismatch,
              "5k tracker flags positive yaw with Right direction as mismatch");
        Check(!snap_for(1, 0.1f, VisionDirection::Left).dir_sign_mismatch,
              "5k tracker accepts positive yaw with Left direction");
        Check(snap_for(1, -0.1f, VisionDirection::Left).dir_sign_mismatch,
              "5k tracker flags negative yaw with Left direction as mismatch");
        Check(!snap_for(1, -0.1f, VisionDirection::Right).dir_sign_mismatch,
              "5k tracker accepts negative yaw with Right direction");
        Check(!snap_for(1, 0.01f, VisionDirection::Right).dir_sign_mismatch,
              "5k tracker ignores direction inside 2 deg deadband");
        Check(!snap_for(0, 0.1f, VisionDirection::Right).dir_sign_mismatch &&
                  !snap_for(0, 0.1f, VisionDirection::Right).has_target,
              "5k tracker no-target frame never flags mismatch");
        VisionTracker off;
        off.OnRawFrame(EncodeVisionFrame(VisionFrame{1, 0.1f, VisionDirection::Right}), 0);
        const VisionSnapshot expired = off.Snapshot(300);
        Check(!expired.online && !expired.has_target && !expired.dir_sign_mismatch,
              "5k tracker clears mismatch once offline");
    }

    // 4. HostFrameParser 噪声/粘包/拆包/孤立 0xA5 压测。
    {
        HostFrameParser parser;
        StudioFrame s_out{};
        VisionFrameRaw v_out{};
        // 视觉帧载荷里故意带 0xA5 与 0xAA 0x55，必须按 16 B 视觉帧整体收下。
        VisionFrame tricky{};
        tricky.state = 1;
        tricky.yaw_rad = 0.25f;
        tricky.direction = VisionDirection::Left;
        tricky.distance_mode = VisionDistanceMode::Near;
        tricky.timestamp_ms = 0x000055AAu; // 字节 AA 55 00 00
        tricky.t_offset_ms = 0x00A5u;      // 字节 A5 00
        const Raw tricky_raw = EncodeVisionFrame(tricky);
        Check(tricky_raw[8] == 0xAA && tricky_raw[9] == 0x55 && tricky_raw[12] == 0xA5,
              "5k parser test frame embeds 0xAA 0x55 and 0xA5 in payload");
        int vis_hits = 0;
        int studio_hits = 0;
        int early_vision = 0;
        for (std::size_t i = 0; i < tricky_raw.size(); ++i) {
            const auto res = parser.FeedByte(tricky_raw[i], s_out, v_out);
            if (i + 1 < tricky_raw.size() && res != HostFrameParser::Result::None) { ++early_vision; }
            if (res == HostFrameParser::Result::Vision) {
                ++vis_hits;
                Check(v_out.bytes == tricky_raw, "5k vision frame with inner magic bytes decoded intact");
            }
        }
        Check(vis_hits == 1 && early_vision == 0 && parser.VisionFrames() == 1,
              "5k half vision frame waits for all 16 bytes then decodes embedded magics");

        // 孤立 0xA5 后紧跟短 Studio 帧：不等凑满 16 B，应立刻丢 0xA5 并解析出 Studio 帧。
        std::array<std::uint8_t, kStudioMaxFrameSize> sf{};
        const std::uint8_t hb[2] = {50, 1};
        const std::size_t hb_len = BuildStudioFrame(HostMsgType::HelloHeartbeat, 5, hb, 2, sf.data(), sf.size());
        Check(hb_len == 10, "5k hello frame is 10 bytes");
        studio_hits = 0;
        bool stalled = false;
        for (std::size_t i = 0; i < 1 + hb_len; ++i) {
            const std::uint8_t b = i == 0 ? static_cast<std::uint8_t>(0xA5) : sf[i - 1];
            const auto res = parser.FeedByte(b, s_out, v_out);
            if (i == 1 + hb_len - 1) {
                stalled = res != HostFrameParser::Result::Studio;
            }
            if (res == HostFrameParser::Result::Studio) {
                ++studio_hits;
                Check(s_out.type == HostMsgType::HelloHeartbeat && s_out.seq == 5 && s_out.len == 2,
                      "5k studio frame after isolated 0xA5 decoded immediately");
            }
        }
        Check(studio_hits == 1 && !stalled, "5k isolated 0xA5 does not stall following short studio frame");

        // 孤立 0xA5 后直接跟 0xAA 0x55 Studio 帧（buf_[1]=0xAA>1 提前重同步）。
        studio_hits = 0;
        const auto feed = [&](std::initializer_list<int> bytes) {
            for (int v : bytes) {
                const auto res = parser.FeedByte(static_cast<std::uint8_t>(v), s_out, v_out);
                if (res == HostFrameParser::Result::Studio) { ++studio_hits; }
                if (res == HostFrameParser::Result::Vision) { ++vis_hits; }
            }
        };
        feed({0xA5});
        for (std::size_t i = 0; i < hb_len; ++i) {
            feed({sf[i]});
        }
        Check(studio_hits == 1, "5k 0xA5 followed by 0xAA 0x55 studio frame resyncs via early discard");

        // 坏视觉帧后紧跟合法视觉帧和 Studio 帧，逐字节与整段两种方式都能恢复。
        Raw broken = ex1;
        broken[15] ^= 0x55u;
        const std::uint8_t ps[2] = {20, 0};
        const std::size_t ps_len = BuildStudioFrame(HostMsgType::HelloHeartbeat, 9, ps, 2, sf.data(), sf.size());
        std::vector<std::uint8_t> stream;
        for (int v : {0x00, 0xFF, 0x12}) { stream.push_back(static_cast<std::uint8_t>(v)); }
        stream.insert(stream.end(), broken.begin(), broken.end());
        stream.insert(stream.end(), ex1.begin(), ex1.end());
        stream.push_back(0xA5); // 孤立噪声
        stream.insert(stream.end(), sf.begin(), sf.begin() + ps_len);
        // 把 ex2 拆成两半粘在中间
        stream.insert(stream.end(), ex2.begin(), ex2.begin() + 7);
        stream.insert(stream.end(), ex2.begin() + 7, ex2.end());
        HostFrameParser p2;
        int v_ok = 0, s_ok = 0, v2_hits = 0, s2_hits = 0;
        for (std::uint8_t b : stream) {
            const auto res = p2.FeedByte(b, s_out, v_out);
            if (res == HostFrameParser::Result::Vision) {
                ++v2_hits;
                if (v_out.bytes == ex1 || v_out.bytes == ex2) { ++v_ok; }
            } else if (res == HostFrameParser::Result::Studio) {
                ++s2_hits;
                if (s_out.type == HostMsgType::HelloHeartbeat && s_out.seq == 9 && s_out.len == 2) { ++s_ok; }
            }
        }
        Check(v2_hits == 2 && v_ok == 2 && s2_hits == 1 && s_ok == 1,
              "5k parser stress: noise + bad vision + valid vision + isolated 0xA5 + studio + split vision");
        Check(p2.CrcErrors() >= 1, "5k parser counts bad vision crc");

        // 两个合法视觉帧粘包，逐字节喂入。
        HostFrameParser p3;
        std::vector<std::uint8_t> two(ex1.begin(), ex1.end());
        two.insert(two.end(), ex2.begin(), ex2.end());
        int two_hits = 0;
        for (std::uint8_t b : two) {
            if (p3.FeedByte(b, s_out, v_out) == HostFrameParser::Result::Vision) { ++two_hits; }
        }
        Check(two_hits == 2 && p3.VisionFrames() == 2, "5k parser decodes two coalesced vision frames");
    }

    // 5. TelemetryVision 精确 26 B 布局；TelemetryFast 103 B、TelemetryEvent 50 B 不变。
    {
        TelemetryVisionPayload vp{};
        vp.board_ms = 0x11223344u;
        vp.yaw_rad = 0.5f;
        vp.vision_ts_ms = 0x55667788u;
        vp.t_offset_ms = 0x1234u;
        vp.age_ms = 0x0102u;
        vp.rx_ok = 0x0304u;
        vp.rx_invalid = 0x0506u;
        vp.rx_crc_errors = 0x0708u;
        vp.flags = 0x0F;
        vp.state = 1;
        vp.direction = 2;
        vp.distance_mode = 1;
        std::array<std::uint8_t, 40> buf{};
        Check(EncodeTelemetryVision(vp, buf.data(), buf.size()) == 26, "5k telemetry vision exact length 26");
        const std::array<std::uint8_t, 26> expected{{
            0x44, 0x33, 0x22, 0x11,
            0x00, 0x00, 0x00, 0x3F,
            0x88, 0x77, 0x66, 0x55,
            0x34, 0x12,
            0x02, 0x01,
            0x04, 0x03,
            0x06, 0x05,
            0x08, 0x07,
            0x0F, 0x01, 0x02, 0x01,
        }};
        Check(std::equal(expected.begin(), expected.end(), buf.begin()),
              "5k telemetry vision exact little-endian layout");
        Check(EncodeTelemetryVision(vp, buf.data(), 25) == 0, "5k telemetry vision rejects short output buffer");
        Check(EncodeTelemetryVision(vp, nullptr, buf.size()) == 0, "5k telemetry vision rejects null output");
        Check(static_cast<std::uint8_t>(HostMsgType::TelemetryVision) == 0x12, "5k TelemetryVision id is 0x12");
        std::array<std::uint8_t, kStudioMaxFrameSize> frame{};
        const std::size_t frame_len = BuildStudioFrame(HostMsgType::TelemetryVision, 3, buf.data(), 26,
                                                       frame.data(), frame.size());
        Check(frame_len == 34 && frame[3] == 0x12 && frame[5] == 26,
              "5k telemetry vision builds 34-byte studio frame with type 0x12");
        TelemetryFastPayload tf{};
        tf.safety_flags = static_cast<std::uint16_t>((1u << 8) | (1u << 9));
        std::array<std::uint8_t, kStudioMaxPayload> fast_buf{};
        Check(EncodeTelemetryFast(tf, fast_buf.data(), fast_buf.size()) == 103 &&
                  fast_buf[10] == 0x00u && fast_buf[11] == 0x03u,
              "5k telemetry fast stays 103 bytes with vision bits 8/9 in safety_flags");
        TelemetryEventPayload te{};
        std::array<std::uint8_t, kStudioMaxPayload> event_buf{};
        Check(EncodeTelemetryEvent(te, event_buf.data(), event_buf.size()) == 50,
              "5k telemetry event stays 50 bytes");
    }
}

struct VisionAimRig {
    VisionAim aim;
    VisionAimInput in{};
    std::uint32_t now = 0;
    std::uint32_t rx = 1;
    VisionAimRig() {
        in.allow = true;
        in.yaw_settled = true;
        in.yaw_target = 0.0;
        in.yaw_min = -1000.0;
        in.yaw_max = 1000.0;
        in.gain = 100.0;
        in.tolerance = kVisionAimTolerance;
        in.vision.online = true;
        in.vision.ever_seen = true;
        in.vision.has_target = true;
        in.vision.rx_ok = rx;
        in.vision.frame.state = 1;
        in.vision.frame.yaw_rad = 0.0f;
        in.vision.frame.direction = VisionDirection::Left;
        in.vision.frame.t_offset_ms = 100;
    }
    VisionAimOutput Step(std::uint32_t delta_ms = 10) {
        now += delta_ms;
        in.now_ms = now;
        return aim.Update(in);
    }
    void SetFrame(float yaw, VisionDirection dir = VisionDirection::Left, bool fresh = true) {
        if (fresh) { ++rx; }
        in.vision.rx_ok = rx;
        in.vision.frame.yaw_rad = yaw;
        in.vision.frame.direction = dir;
        in.vision.frame.state = 1;
        in.vision.online = true;
        in.vision.has_target = true;
        in.vision.dir_sign_mismatch = false;
    }
    void RunToCollect() {
        for (int i = 0; i < 200 && aim.State() != VisionAimState::Collect; ++i) { Step(); }
    }
    VisionAimOutput FeedWindow(float yaw, VisionDirection dir = VisionDirection::Left) {
        RunToCollect();
        VisionAimOutput out{};
        for (std::uint32_t f = 0; f < kVisionAimFrames; ++f) {
            SetFrame(yaw, dir);
            out = Step();
        }
        return out;
    }
};

void TestFiveM() {
    // 1. 参数表与门控。
    {
        TunableParamStore store;
        Check(store.Count() == 41 && store.Count() <= 64, "5m param table has 41 entries and fits 64 slots");
        const ParamDesc *gain_desc = store.FindDesc(45);
        const ParamDesc *tol_desc = store.FindDesc(46);
        Check(gain_desc != nullptr && gain_desc->id == ParamId::VisionYawGain &&
                  Near(gain_desc->default_val, 945.0) && Near(gain_desc->min_val, -3000.0) &&
                  Near(gain_desc->max_val, 3000.0) && gain_desc->clamp_on_oob,
              "5m param 45 VisionYawGain defaults to the calibrated 945 and clamps to +/-3000");
        Check(Near(kVisionYawGain, 945.0),
              "5m calibrated vision yaw gain default constant is 945");
        Check(tol_desc != nullptr && tol_desc->id == ParamId::VisionAimTolerance &&
                  Near(tol_desc->default_val, static_cast<float>(Radians(0.15)), 1e-7) &&
                  Near(tol_desc->min_val, 0.0005, 1e-9) && Near(tol_desc->max_val, 0.0175, 1e-9) &&
                  tol_desc->clamp_on_oob,
              "5m param 46 VisionAimTolerance defaults to 0.15deg and clamps to 0.0005..0.0175");
        Check(store.SchemaHash() != 3780527130u && store.SchemaHash() != 0,
              "5m new params change the schema hash");
        float val = 0;
        Check(store.GetParam(static_cast<std::uint16_t>(ParamId::VisionYawGain), val) &&
                  Near(val, 945.0) &&
                  store.GetParam(static_cast<std::uint16_t>(ParamId::VisionAimTolerance), val) &&
                  Near(val, static_cast<float>(Radians(0.15)), 1e-7),
              "5m vision params read back the calibrated defaults");
        ParamWriteGate gate;
        gate.mode = Mode::Manual;
        float actual = 0;
        Check(store.SetParam(45, 123.0f, gate, actual) == ParamAckStatus::Ok && Near(actual, 123.0) &&
                  store.SetParam(46, 0.005f, gate, actual) == ParamAckStatus::Ok && Near(actual, 0.005),
              "5m vision params writable in idle manual");
        Check(store.SetParam(45, -5000.0f, gate, actual) == ParamAckStatus::Clamped &&
                  Near(actual, -3000.0) &&
                  store.SetParam(45, 5000.0f, gate, actual) == ParamAckStatus::Clamped &&
                  Near(actual, 3000.0) &&
                  store.SetParam(46, 0.1f, gate, actual) == ParamAckStatus::Clamped &&
                  Near(actual, 0.0175),
              "5m vision params clamp out-of-range writes");
        Check(store.CommitSwap(gate) && Near(store.Active().vision_yaw_gain, 3000.0) &&
                  Near(store.Active().vision_aim_tolerance, 0.0175),
              "5m vision params commit to active params");
        const auto forbidden = [&](const char *label, auto mutate) {
            ParamWriteGate g = gate;
            mutate(g);
            Check(store.SetParam(45, 10.0f, g, actual) == ParamAckStatus::ForbiddenState, label);
        };
        forbidden("5m param write rejected in automatic mode",
                  [](ParamWriteGate &g) { g.mode = Mode::Automatic; });
        forbidden("5m param write rejected while busy", [](ParamWriteGate &g) { g.busy = true; });
        forbidden("5m param write rejected when latched",
                  [](ParamWriteGate &g) { g.latch_state = LatchState::Latched; });
        Check(store.ResetAll(gate) == ParamAckStatus::Ok && store.CommitSwap(gate) &&
                  Near(store.Active().vision_yaw_gain, 945.0) &&
                  Near(store.Active().vision_aim_tolerance, static_cast<float>(Radians(0.15)), 1e-7),
              "5m ResetAll restores the calibrated vision defaults");
    }

    // 2. 门控：allow=false 时保持 Disabled，大误差目标也不写目标。
    {
        VisionAimInput base{};
        base.now_ms = 0;
        base.yaw_settled = true;
        base.yaw_target = 5.0;
        base.yaw_min = -100.0;
        base.yaw_max = 100.0;
        base.gain = 100.0;
        base.tolerance = kVisionAimTolerance;
        base.vision.online = true;
        base.vision.has_target = true;
        base.vision.rx_ok = 1;
        base.vision.frame.state = 1;
        base.vision.frame.yaw_rad = 1.0f;
        base.vision.frame.direction = VisionDirection::Left;
        base.vision.frame.t_offset_ms = 100;
        const char *reasons[] = {
            "5m gate off: fault",
            "5m gate off: powerless",
            "5m gate off: estop",
            "5m gate off: yaw not homed",
            "5m gate off: manual non-Aim group",
            "5m gate off: yaw stick input",
            "5m gate off: sequence busy",
            "5m gate off: remote offline without match override",
            "5m gate off: leave_manual",
        };
        for (const char *reason : reasons) {
            VisionAim blocked;
            VisionAimInput in = base;
            in.allow = false;
            bool ok = true;
            for (int i = 0; i < 50; ++i) {
                in.now_ms = static_cast<std::uint32_t>(i * 10);
                in.vision.rx_ok = static_cast<std::uint32_t>(1 + i);
                in.yaw_target += 5.0;
                const VisionAimOutput out = blocked.Update(in);
                ok = ok && !out.set_target && out.state == VisionAimState::Disabled && !out.aligned;
            }
            Check(ok && blocked.State() == VisionAimState::Disabled && !blocked.Aligned(), reason);
        }
        VisionAim enabled;
        VisionAimInput in = base;
        in.allow = true;
        in.now_ms = 0;
        const VisionAimOutput first = enabled.Update(in);
        Check(first.state == VisionAimState::WaitSettle && !first.set_target,
              "5m allow=true enters WaitSettle without immediate action");
    }

    // 3. 停稳与延迟。
    {
        VisionAimRig rig;
        rig.in.yaw_settled = false;
        VisionAimOutput out{};
        bool unsettled_ok = true;
        for (int i = 0; i < 50; ++i) {
            out = rig.Step(10);
            unsettled_ok = unsettled_ok && out.state == VisionAimState::WaitSettle && !out.set_target;
        }
        Check(unsettled_ok, "5m unsettled yaw never starts the stable timer");
        rig.in.yaw_settled = true;
        out = rig.Step(10);
        Check(out.state == VisionAimState::WaitSettle,
              "5m first settled sample does not complete 100 ms");
        out = rig.Step(90);
        Check(out.state == VisionAimState::WaitSettle, "5m 90 ms settled stays in WaitSettle");
        out = rig.Step(9);
        Check(out.state == VisionAimState::WaitSettle, "5m 99 ms settled stays in WaitSettle");
        out = rig.Step(1);
        Check(out.state == VisionAimState::WaitDelay && !out.set_target,
              "5m 100 ms consecutive settled enters WaitDelay");
        out = rig.Step(149);
        Check(out.state == VisionAimState::WaitDelay,
              "5m t_offset=100 stays WaitDelay at 149 ms");
        out = rig.Step(1);
        Check(out.state == VisionAimState::Collect,
              "5m t_offset=100 enters Collect after 150 ms delay");
    }
    {
        VisionAimRig fast;
        fast.in.vision.frame.t_offset_ms = 0;
        Check(fast.Step(10).state == VisionAimState::WaitSettle,
              "5m t_offset=0 starts settling");
        VisionAimOutput out = fast.Step(100);
        Check(out.state == VisionAimState::WaitDelay, "5m t_offset=0 clamps delay to 100 ms");
        out = fast.Step(99);
        Check(out.state == VisionAimState::WaitDelay, "5m t_offset=0 stays WaitDelay at 99 ms");
        out = fast.Step(1);
        Check(out.state == VisionAimState::Collect, "5m t_offset=0 enters Collect at 100 ms");
    }
    {
        VisionAimRig huge;
        huge.in.vision.frame.t_offset_ms = 25600;
        huge.Step(10);
        VisionAimOutput out = huge.Step(100);
        Check(out.state == VisionAimState::WaitDelay, "5m t_offset=25600 clamps delay to 400 ms");
        out = huge.Step(399);
        Check(out.state == VisionAimState::WaitDelay,
              "5m t_offset=25600 stays WaitDelay at 399 ms");
        out = huge.Step(1);
        Check(out.state == VisionAimState::Collect, "5m t_offset=25600 enters Collect at 400 ms");
    }
    {
        VisionAimRig loss;
        loss.Step(10);
        VisionAimOutput out = loss.Step(100);
        Check(out.state == VisionAimState::WaitDelay, "5m delay-loss rig reaches WaitDelay");
        loss.in.yaw_settled = false;
        out = loss.Step(10);
        Check(out.state == VisionAimState::WaitSettle && !out.set_target,
              "5m losing settle during delay returns to WaitSettle");
        loss.in.yaw_settled = true;
        out = loss.Step(10);
        Check(out.state == VisionAimState::WaitSettle,
              "5m re-settling starts a fresh 100 ms window");
        out = loss.Step(99);
        Check(out.state == VisionAimState::WaitSettle, "5m re-settling 99 ms stays WaitSettle");
        out = loss.Step(1);
        Check(out.state == VisionAimState::WaitDelay && !out.set_target,
              "5m re-settling 100 ms re-enters WaitDelay");
    }

    // 4. 新帧识别与平均。
    {
        VisionAimRig rig;
        VisionAimOutput out{};
        rig.RunToCollect();
        Check(rig.aim.State() == VisionAimState::Collect,
              "5m reaches Collect ready for new frames");
        bool repeated_ok = true;
        for (int i = 0; i < 20; ++i) {
            out = rig.Step(10);
            repeated_ok = repeated_ok && !out.set_target && out.state == VisionAimState::Collect;
        }
        Check(repeated_ok, "5m repeated rx_ok snapshot is not counted as a new frame");
        rig.SetFrame(0.015625f, VisionDirection::Left);
        out = rig.Step(10);
        Check(!out.set_target && out.state == VisionAimState::Collect,
              "5m first new frame counted without action");
        rig.SetFrame(0.015625f, VisionDirection::Left, false);
        out = rig.Step(10);
        Check(!out.set_target && out.state == VisionAimState::Collect,
              "5m duplicate rx_ok after a new frame is not counted");
        rig.SetFrame(0.046875f, VisionDirection::Left);
        out = rig.Step(10);
        Check(!out.set_target && out.state == VisionAimState::Collect,
              "5m second new frame still waits for the third");
        rig.SetFrame(0.03125f, VisionDirection::Left);
        out = rig.Step(10);
        Check(out.set_target && out.state == VisionAimState::WaitSettle && !out.aligned &&
                  Near(out.target_rad, 3.125, 1e-9),
              "5m third new frame averages yaw and writes one target");
    }
    {
        const auto check_invalid_clears = [](const char *label, auto mutate) {
            VisionAimRig r;
            r.RunToCollect();
            r.SetFrame(0.03125f, VisionDirection::Left);
            VisionAimOutput o = r.Step(10);
            Check(o.state == VisionAimState::Collect && !o.set_target,
                  "5m collect starts a window before invalid input");
            mutate(r.in);
            o = r.Step(10);
            Check(o.state == VisionAimState::WaitSettle && !o.set_target && !o.aligned, label);
        };
        check_invalid_clears("5m offline clears the window and returns to WaitSettle",
                             [](VisionAimInput &in) { in.vision.online = false; });
        check_invalid_clears("5m no target clears the window and returns to WaitSettle",
                             [](VisionAimInput &in) {
                                 in.vision.has_target = false;
                                 in.vision.frame.state = 0;
                             });
        check_invalid_clears("5m dir_sign_mismatch clears the window and returns to WaitSettle",
                             [](VisionAimInput &in) { in.vision.dir_sign_mismatch = true; });
    }
    {
        VisionAimRig rig;
        rig.RunToCollect();
        rig.SetFrame(0.03125f, VisionDirection::Left);
        VisionAimOutput out = rig.Step(10);
        Check(out.state == VisionAimState::Collect, "5m timeout rig counts first frame");
        rig.SetFrame(0.03125f, VisionDirection::Left);
        out = rig.Step(10);
        Check(out.state == VisionAimState::Collect, "5m timeout rig counts second frame");
        out = rig.Step(580);
        Check(out.state == VisionAimState::Collect && !out.set_target,
              "5m collect window stays at exactly 600 ms");
        out = rig.Step(1);
        Check(out.state == VisionAimState::WaitSettle && !out.set_target,
              "5m collect window times out after 600 ms and clears");
    }

    // 5. 到位与 direction 口径。
    {
        VisionAimRig aligned;
        VisionAimOutput out = aligned.FeedWindow(0.001f, VisionDirection::Center);
        Check(!out.set_target && out.state == VisionAimState::Hold && out.aligned &&
                  aligned.aim.Aligned() && out.event == VisionAimEvent::Aligned,
              "5m within tolerance and direction=0 is aligned without a target write");
        VisionAimRig left;
        out = left.FeedWindow(0.001f, VisionDirection::Left);
        Check(!out.set_target && out.state == VisionAimState::Hold && !out.aligned &&
                  !left.aim.Aligned() && out.event == VisionAimEvent::None,
              "5m direction=1 within tolerance is not aligned and does not write a target");
        VisionAimRig right;
        out = right.FeedWindow(0.001f, VisionDirection::Right);
        Check(!out.set_target && out.state == VisionAimState::Hold && !out.aligned,
              "5m direction=2 within tolerance is not aligned and does not write a target");
        VisionAimRig fine;
        out = fine.FeedWindow(0.03125f, VisionDirection::Center);
        Check(out.set_target && out.state == VisionAimState::WaitSettle && !out.aligned &&
                  Near(out.target_rad, 3.125, 1e-9),
              "5m direction=0 above tolerance still fine-tunes from yaw");
    }

    // 6. 换算与符号、gain=0、单步限幅、最多 3 次修正。
    {
        VisionAimRig pos;
        VisionAimOutput out = pos.FeedWindow(0.03125f, VisionDirection::Left);
        Check(out.set_target && Near(out.target_rad, 3.125, 1e-9),
              "5m positive gain moves the target positive");
        VisionAimRig neg;
        neg.in.gain = -100.0;
        out = neg.FeedWindow(0.03125f, VisionDirection::Left);
        Check(out.set_target && Near(out.target_rad, -3.125, 1e-9),
              "5m negative gain moves the target negative");
        VisionAimRig zero;
        zero.in.gain = 0.0;
        out = zero.FeedWindow(0.03125f, VisionDirection::Left);
        Check(!out.set_target && out.state == VisionAimState::Hold && !out.aligned &&
                  out.event == VisionAimEvent::Uncalibrated,
              "5m gain=0 holds without action and reports uncalibrated");
        bool zero_hold_ok = true;
        for (std::uint32_t f = 0; f < kVisionAimFrames; ++f) {
            zero.SetFrame(0.2f, VisionDirection::Left);
            out = zero.Step(10);
            zero_hold_ok = zero_hold_ok && !out.set_target && out.state == VisionAimState::Hold;
        }
        Check(zero_hold_ok, "5m gain=0 Hold never reacquires even above 0.30 deg");
        VisionAimRig big;
        out = big.FeedWindow(static_cast<float>(kPi), VisionDirection::Center);
        Check(out.set_target && Near(out.target_rad, 100.0 * kVisionAimMaxStepRad, 1e-6) &&
                  Near(kVisionAimMaxStepRad, Radians(3.0), 1e-12),
              "5m large yaw is clamped to the 3 deg single-step limit");
        VisionAimRig moves;
        bool moves_ok = true;
        for (int i = 0; i < 3; ++i) {
            out = moves.FeedWindow(0.03125f, VisionDirection::Left);
            moves_ok = moves_ok && out.set_target && out.state == VisionAimState::WaitSettle &&
                Near(out.target_rad, 3.125 * (i + 1), 1e-6);
            moves.in.yaw_target = out.target_rad;
        }
        Check(moves_ok, "5m three moves accumulate from the current target");
        out = moves.FeedWindow(0.03125f, VisionDirection::Left);
        Check(!out.set_target && out.state == VisionAimState::Hold && !out.aligned &&
                  out.event == VisionAimEvent::Stopped,
              "5m fourth correction attempt gives up and stops");
        bool giveup_hold_ok = true;
        for (std::uint32_t f = 0; f < kVisionAimFrames; ++f) {
            moves.SetFrame(0.2f, VisionDirection::Left);
            out = moves.Step(10);
            giveup_hold_ok = giveup_hold_ok && !out.set_target && out.state == VisionAimState::Hold;
        }
        Check(giveup_hold_ok, "5m give_up Hold never reacquires after a large error");
    }

    // 7. 软限位与同向顶限。
    {
        VisionAimRig high;
        high.in.yaw_target = 9.5;
        high.in.yaw_min = -10.0;
        high.in.yaw_max = 10.0;
        VisionAimOutput out = high.FeedWindow(0.03125f, VisionDirection::Left);
        Check(out.set_target && Near(out.target_rad, 10.0, 1e-9),
              "5m target is clamped to yaw_max");
        VisionAimRig low;
        low.in.yaw_target = -9.5;
        low.in.yaw_min = -10.0;
        low.in.yaw_max = 10.0;
        out = low.FeedWindow(-0.03125f, VisionDirection::Right);
        Check(out.set_target && Near(out.target_rad, -10.0, 1e-9),
              "5m target is clamped to yaw_min");
        VisionAimRig dead;
        dead.in.yaw_target = 10.0;
        dead.in.yaw_min = -10.0;
        dead.in.yaw_max = 10.0;
        out = dead.FeedWindow(0.03125f, VisionDirection::Left);
        Check(!out.set_target && out.state == VisionAimState::Hold && !out.aligned &&
                  out.event == VisionAimEvent::Stopped,
              "5m pushing outward at the soft limit gives up without rewriting the target");
        VisionAimRig inward;
        inward.in.yaw_target = 10.0;
        inward.in.yaw_min = -10.0;
        inward.in.yaw_max = 10.0;
        out = inward.FeedWindow(-0.03125f, VisionDirection::Right);
        Check(out.set_target && Near(out.target_rad, 6.875, 1e-9),
              "5m reversed error moves the target inward from the limit");
    }

    // 8. 保持、再捕获与滞环。
    {
        VisionAimRig rig;
        VisionAimOutput out = rig.FeedWindow(0.001f, VisionDirection::Center);
        Check(out.aligned && out.state == VisionAimState::Hold && !out.set_target,
              "5m aligned Hold established");
        bool small_ok = true;
        for (std::uint32_t f = 0; f < kVisionAimFrames; ++f) {
            rig.SetFrame(0.004f, VisionDirection::Center);
            out = rig.Step(10);
            small_ok = small_ok && !out.set_target && out.state == VisionAimState::Hold;
        }
        Check(small_ok && !out.aligned && !rig.aim.Aligned(),
              "5m residual between tolerance and 0.30 deg holds without reacquiring");
        out = VisionAimOutput{};
        for (std::uint32_t f = 0; f < kVisionAimFrames; ++f) {
            rig.SetFrame(0.001f, VisionDirection::Center);
            out = rig.Step(10);
        }
        Check(out.aligned && out.state == VisionAimState::Hold &&
                  out.event == VisionAimEvent::Aligned && !out.set_target,
              "5m aligned flips back true inside tolerance with direction=0");
        bool re_ok = true;
        out = VisionAimOutput{};
        for (std::uint32_t f = 0; f < kVisionAimFrames; ++f) {
            rig.SetFrame(0.006f, VisionDirection::Center);
            out = rig.Step(10);
            re_ok = re_ok && !out.set_target;
        }
        Check(re_ok && out.state == VisionAimState::WaitSettle && !out.aligned && !rig.aim.Aligned(),
              "5m residual above 0.30 deg clears aligned and reacquires through WaitSettle");
        out = rig.FeedWindow(0.03125f, VisionDirection::Center);
        Check(out.set_target && Near(out.target_rad, 3.125, 1e-9),
              "5m reacquired aim acts again after settling");
    }

    // 9. 离线、无目标、符号矛盾：保持目标、不写目标、不故障；恢复后重新收敛。
    {
        VisionAimRig rig;
        VisionAimOutput out = rig.FeedWindow(0.001f, VisionDirection::Center);
        Check(out.aligned && rig.aim.State() == VisionAimState::Hold,
              "5m offline rig starts aligned in Hold");
        rig.in.vision.online = false;
        out = rig.Step(10);
        Check(out.state == VisionAimState::Hold && !out.set_target,
              "5m offline in Hold keeps the target and stays in Hold");
        bool offline_ok = true;
        for (int i = 0; i < 10; ++i) {
            out = rig.Step(10);
            offline_ok = offline_ok && out.state == VisionAimState::Hold && !out.set_target;
        }
        Check(offline_ok, "5m prolonged offline never writes a target");
        bool reacquire_ok = true;
        out = VisionAimOutput{};
        for (std::uint32_t f = 0; f < kVisionAimFrames; ++f) {
            rig.SetFrame(0.03125f, VisionDirection::Center);
            out = rig.Step(10);
            reacquire_ok = reacquire_ok && !out.set_target;
        }
        Check(reacquire_ok && out.state == VisionAimState::WaitSettle && !out.aligned,
              "5m vision recovery after offline reacquires from Hold");
        out = rig.FeedWindow(0.03125f, VisionDirection::Center);
        Check(out.set_target && Near(out.target_rad, 3.125, 1e-9),
              "5m vision recovery converges with a fresh target");
    }
    {
        VisionAimRig rig;
        rig.RunToCollect();
        rig.SetFrame(0.03125f, VisionDirection::Left);
        VisionAimOutput out = rig.Step(10);
        Check(out.state == VisionAimState::Collect, "5m no-target rig counts one frame");
        rig.in.vision.has_target = false;
        rig.in.vision.frame.state = 0;
        out = rig.Step(10);
        Check(out.state == VisionAimState::WaitSettle && !out.set_target,
              "5m loss of target in Collect clears and returns to WaitSettle");
        out = rig.FeedWindow(0.03125f, VisionDirection::Left);
        Check(out.set_target && Near(out.target_rad, 3.125, 1e-9),
              "5m target recovery converges after waiting for fresh frames");
    }
    {
        VisionAimRig rig;
        rig.RunToCollect();
        rig.SetFrame(0.03125f, VisionDirection::Left);
        VisionAimOutput out = rig.Step(10);
        Check(out.state == VisionAimState::Collect, "5m mismatch rig counts one frame");
        rig.in.vision.dir_sign_mismatch = true;
        out = rig.Step(10);
        Check(out.state == VisionAimState::WaitSettle && !out.set_target,
              "5m dir_sign_mismatch in Collect returns to WaitSettle without action");
    }
    {
        VisionAimRig rig;
        VisionAimOutput out = rig.FeedWindow(0.001f, VisionDirection::Center);
        Check(out.aligned && rig.aim.State() == VisionAimState::Hold,
              "5m mismatch-hold rig starts aligned");
        bool mismatch_ok = true;
        for (std::uint32_t f = 0; f < kVisionAimFrames; ++f) {
            rig.SetFrame(0.05f, VisionDirection::Left);
            rig.in.vision.dir_sign_mismatch = true;
            out = rig.Step(10);
            mismatch_ok = mismatch_ok && !out.set_target && out.state == VisionAimState::Hold;
        }
        Check(mismatch_ok, "5m dir_sign_mismatch frames in Hold do not act");
        rig.in.vision.dir_sign_mismatch = false;
        bool recover_ok = true;
        out = VisionAimOutput{};
        for (std::uint32_t f = 0; f < kVisionAimFrames; ++f) {
            rig.SetFrame(0.001f, VisionDirection::Center);
            out = rig.Step(10);
            recover_ok = recover_ok && !out.set_target;
        }
        Check(recover_ok && out.state == VisionAimState::Hold && out.aligned,
              "5m Hold recovers aligned once mismatch frames stop");
    }

    // 10. 超时/复位。
    {
        VisionAimRig rig;
        rig.in.yaw_settled = false;
        rig.SetFrame(0.03125f, VisionDirection::Left);
        VisionAimOutput out{};
        bool pre_ok = true;
        for (int i = 0; i < 800; ++i) {
            out = rig.Step(10);
            pre_ok = pre_ok && out.state == VisionAimState::WaitSettle && !out.set_target;
        }
        Check(pre_ok, "5m unsettled yaw stays WaitSettle before 8 s");
        out = rig.Step(10);
        Check(out.state == VisionAimState::WaitSettle && !out.set_target,
              "5m unsettled at exactly 8000 ms still waits");
        out = rig.Step(10);
        Check(out.state == VisionAimState::Hold && !out.set_target && !out.aligned &&
                  out.event == VisionAimEvent::Stopped && !rig.aim.Aligned(),
              "5m unsettled over 8 s gives up into Hold without action");
        bool hold_ok = true;
        for (int i = 0; i < 20; ++i) {
            out = rig.Step(10);
            hold_ok = hold_ok && out.state == VisionAimState::Hold && !out.set_target;
        }
        Check(hold_ok, "5m settle timeout Hold stays without action");
    }
    {
        VisionAimRig rig;
        VisionAimOutput first = rig.FeedWindow(0.03125f, VisionDirection::Left);
        rig.in.yaw_target = first.target_rad;
        VisionAimOutput second = rig.FeedWindow(0.03125f, VisionDirection::Left);
        rig.in.yaw_target = second.target_rad;
        Check(first.set_target && second.set_target && Near(second.target_rad, 6.25, 1e-9),
              "5m reset rig completes two moves before gating off");
        rig.in.allow = false;
        VisionAimOutput off = rig.Step(10);
        Check(off.state == VisionAimState::Disabled && !off.set_target && !off.aligned &&
                  rig.aim.State() == VisionAimState::Disabled,
              "5m allow=false disables and clears output state");
        rig.in.allow = true;
        bool three_moves = true;
        for (int i = 0; i < 3; ++i) {
            VisionAimOutput out = rig.FeedWindow(0.03125f, VisionDirection::Left);
            three_moves = three_moves && out.set_target && out.state == VisionAimState::WaitSettle;
            rig.in.yaw_target = out.target_rad;
        }
        VisionAimOutput after = rig.FeedWindow(0.03125f, VisionDirection::Left);
        Check(three_moves && !after.set_target && after.state == VisionAimState::Hold,
              "5m allow=false cleared moves so three fresh moves are allowed");
    }
    {
        VisionAimRig rig;
        rig.in.yaw_target = 10.0;
        rig.in.yaw_min = -10.0;
        rig.in.yaw_max = 10.0;
        VisionAimOutput out = rig.FeedWindow(0.03125f, VisionDirection::Left);
        Check(!out.set_target && out.state == VisionAimState::Hold &&
                  out.event == VisionAimEvent::Stopped,
              "5m give-up reset rig reaches give_up at the soft limit");
        rig.in.allow = false;
        rig.Step(10);
        rig.in.allow = true;
        out = rig.FeedWindow(-0.03125f, VisionDirection::Right);
        Check(out.set_target && out.state == VisionAimState::WaitSettle &&
                  Near(out.target_rad, 6.875, 1e-9),
              "5m allow=false clears give_up so reversed error moves inward");
    }
    {
        VisionAimRig rig;
        VisionAimOutput out = rig.FeedWindow(0.001f, VisionDirection::Center);
        Check(out.aligned, "5m aligned-reset rig reaches aligned");
        rig.in.allow = false;
        out = rig.Step(10);
        Check(out.state == VisionAimState::Disabled && !out.aligned && !rig.aim.Aligned(),
              "5m allow=false clears aligned");
    }

    // 11. 与 VisionTracker/EncodeVisionFrame 联测与遥测尺寸。
    {
        VisionTracker tracker;
        VisionAim aim;
        VisionAimInput in{};
        in.allow = true;
        in.yaw_settled = true;
        in.yaw_target = 0.0;
        in.yaw_min = -100.0;
        in.yaw_max = 100.0;
        in.gain = 100.0;
        in.tolerance = kVisionAimTolerance;
        VisionFrame frame{};
        frame.state = 1;
        frame.yaw_rad = 0.03125f;
        frame.direction = VisionDirection::Left;
        frame.distance_mode = VisionDistanceMode::Normal;
        frame.t_offset_ms = 100;
        std::uint32_t collect_ms = 0;
        std::uint32_t action_ms = 0;
        int actions = 0;
        double action_target = 0;
        std::uint32_t frame_time = 0;
        for (std::uint32_t t = 0; t <= 400; t += 10) {
            while (frame_time <= t) {
                frame.timestamp_ms = 0x1000u + frame_time;
                tracker.OnRawFrame(EncodeVisionFrame(frame), frame_time);
                frame_time += 33;
            }
            in.now_ms = t;
            in.vision = tracker.Snapshot(t);
            const VisionAimOutput out = aim.Update(in);
            if (out.set_target) {
                ++actions;
                action_ms = t;
                action_target = out.target_rad;
            }
            if (collect_ms == 0 && aim.State() == VisionAimState::Collect) { collect_ms = t; }
        }
        Check(collect_ms == 250, "5m tracker feed enters Collect at settle 100 ms + delay 150 ms");
        Check(actions == 1 && action_ms == 330 && Near(action_target, 3.125, 1e-9),
              "5m tracker feed acts after three new frames at 30 Hz");
        TelemetryVisionPayload vp{};
        std::array<std::uint8_t, 40> vbuf{};
        Check(EncodeTelemetryVision(vp, vbuf.data(), vbuf.size()) == 26,
              "5m TelemetryVision stays 26 bytes");
        TelemetryFastPayload tf{};
        std::array<std::uint8_t, kStudioMaxPayload> fbuf{};
        Check(EncodeTelemetryFast(tf, fbuf.data(), fbuf.size()) == 103,
              "5m TelemetryFast stays 103 bytes");
        TelemetryEventPayload te{};
        std::array<std::uint8_t, kStudioMaxPayload> ebuf{};
        Check(EncodeTelemetryEvent(te, ebuf.data(), ebuf.size()) == 50,
              "5m TelemetryEvent stays 50 bytes");
    }
}

// 任务 5o：带模拟 yaw 运动与视觉闭环的流程测试替身，按硬件顺序先算视觉再 Tick。
struct VisionAutoIo : public FakeIo {
    VisionAim aim;
    VisionAimInput vin{};
    VisionSnapshot vision{};
    bool online = true;
    bool has_target = true;
    bool dir_sign_mismatch = false;
    VisionDirection direction = VisionDirection::Center;
    double gain = 100.0;
    double tolerance = kVisionAimTolerance;
    double yaw_min = -100.0;
    double yaw_max = 100.0;
    double aim_point = 0.0;
    double yaw_target = 0.0;
    double yaw_pos = 0.0;
    double fixed_yaw_rad = 0.0;
    bool converge = true;
    int yaw_ticks = 0;
    int yaw_move_ticks = 2;
    int unsettled_force_ticks = 0;
    bool automatic_mode = true;
    std::uint32_t now_ms = 0;
    std::uint32_t rx_ok = 0;
    double current_time = 0.0;
    int vision_ramp_to = 0;
    double last_ramp_to_time = -1.0;
    double pre_unlock_yaw_rad = 0.0;
    VisionAimState last_aim_state = VisionAimState::Disabled;
    VisionAimState pre_unlock_state = VisionAimState::Disabled;
    double drift_on_unlock = 0.0;
    bool vision_ready_ = false;

    VisionAutoIo() {
        vision.online = true;
        vision.ever_seen = true;
        vision.has_target = true;
        vision.frame.state = 1;
        vision.frame.direction = VisionDirection::Center;
        vision.frame.t_offset_ms = 100;
    }

    double YawErrorRad() const {
        if (gain != 0.0) {
            return converge ? (aim_point - yaw_pos) / gain : fixed_yaw_rad;
        }
        return fixed_yaw_rad;
    }

    void SetLock(double angle) override {
        const int before = unlocks;
        FakeIo::SetLock(angle);
        if (unlocks != before) {
            pre_unlock_yaw_rad = YawErrorRad();
            pre_unlock_state = last_aim_state;
            if (drift_on_unlock != 0.0 && gain != 0.0) {
                aim_point += gain * drift_on_unlock;
            }
        }
    }

    bool VisionAimReady() const override { return vision_ready_; }

    void HoldYawUnsettled(int ticks) {
        unsettled_force_ticks = ticks;
        yaw_ticks = 0;
        state.aimed = false;
    }

    void ConfigureVision() {
        vision.online = online;
        vision.has_target = has_target;
        vision.dir_sign_mismatch = dir_sign_mismatch;
        vision.rx_ok = ++rx_ok;
        vision.frame.state = has_target ? 1 : 0;
        vision.frame.direction = direction;
        vision.frame.t_offset_ms = 100;
        vision.frame.timestamp_ms = now_ms;
        vision.frame.yaw_rad = static_cast<float>(YawErrorRad());
    }

    void UpdateVisionAim(const LaunchSequence &sequence) {
        vin.now_ms = now_ms;
        vin.vision = vision;
        vin.allow = automatic_mode && sequence.VisionAiming();
        vin.yaw_settled = state.aimed;
        vin.yaw_target = yaw_target;
        vin.yaw_min = yaw_min;
        vin.yaw_max = yaw_max;
        vin.gain = gain;
        vin.tolerance = tolerance;
        const VisionAimOutput out = aim.Update(vin);
        if (out.set_target) {
            yaw_target = out.target_rad;
            yaw_ticks = yaw_move_ticks;
            state.aimed = false;
            ++vision_ramp_to;
            last_ramp_to_time = current_time;
        }
        vision_ready_ = vin.allow && out.done;
        if (vin.allow) { last_aim_state = out.state; }
    }

    void AdvanceYaw() {
        if (unsettled_force_ticks > 0) {
            --unsettled_force_ticks;
            state.aimed = unsettled_force_ticks == 0;
            return;
        }
        if (yaw_ticks > 0) {
            --yaw_ticks;
            if (yaw_ticks == 0) { yaw_pos = yaw_target; }
            state.aimed = yaw_ticks == 0;
            return;
        }
        state.aimed = true;
    }

    void Step(double now, LaunchSequence &sequence) {
        current_time = now;
        now_ms = static_cast<std::uint32_t>(std::llround(now * 1000.0));
        FakeIo::Advance();
        ConfigureVision();
        UpdateVisionAim(sequence);
        sequence.Tick(now);
        AdvanceYaw();
    }
};

struct VisionFlowSummary {
    std::vector<double> aim_entry_errors;
    std::vector<double> aim_durations;
    std::vector<int> aim_ramps;
    std::vector<double> unlock_errors;
    std::vector<VisionAimState> unlock_states;
    bool vision_aiming_ok = true;
    double total_seconds = 0.0;
};

VisionFlowSummary RunVisionFlow(VisionAutoIo &io, LaunchSequence &sequence,
                                double max_seconds = 60.0) {
    VisionFlowSummary summary;
    double now = 0.0;
    bool in_aim = false;
    double aim_start = 0.0;
    int ramps_at_aim = 0;
    int recorded_unlocks = io.unlocks;
    for (int tick = 0; tick < 60000 && sequence.Busy() && now <= max_seconds; ++tick) {
        io.Step(now, sequence);
        const std::string step = sequence.StepName();
        if (step == "瞄准：等 yaw / pitch 到位") {
            if (!in_aim) {
                in_aim = true;
                aim_start = now;
                ramps_at_aim = io.vision_ramp_to;
                summary.aim_entry_errors.push_back(std::fabs(io.YawErrorRad()));
            }
            if (!sequence.VisionAiming() && !io.vision_ready_) {
                summary.vision_aiming_ok = false;
            }
            if (now > aim_start + 1e-9 && io.aim.State() == VisionAimState::Disabled) {
                summary.vision_aiming_ok = false;
            }
        }
        if (io.unlocks > recorded_unlocks) {
            recorded_unlocks = io.unlocks;
            summary.unlock_errors.push_back(std::fabs(io.pre_unlock_yaw_rad));
            summary.unlock_states.push_back(io.pre_unlock_state);
            if (in_aim) {
                in_aim = false;
                summary.aim_durations.push_back(now - aim_start);
                summary.aim_ramps.push_back(io.vision_ramp_to - ramps_at_aim);
            }
        }
        now += 0.01;
        summary.total_seconds = now;
    }
    return summary;
}

void TestFiveO() {
    // 1. VisionAimOutput.done 边界。
    {
        VisionAimRig rig;
        VisionAimOutput out = rig.Step(10);
        Check(out.state == VisionAimState::WaitSettle && !out.done,
              "5o done false while WaitSettle");
        out = rig.Step(100);
        Check(out.state == VisionAimState::WaitDelay && !out.done,
              "5o done false while WaitDelay");
        out = rig.Step(150);
        Check(out.state == VisionAimState::Collect && !out.done,
              "5o done false when entering Collect");
        rig.SetFrame(0.001f, VisionDirection::Center);
        out = rig.Step(10);
        Check(out.state == VisionAimState::Collect && !out.done,
              "5o done false while collecting the first frame");
    }
    {
        VisionAimRig aligned;
        VisionAimOutput out = aligned.FeedWindow(0.001f, VisionDirection::Center);
        Check(out.state == VisionAimState::Hold && out.aligned && out.done,
              "5o done true in aligned Hold");
    }
    {
        VisionAimRig off_dir;
        VisionAimOutput out = off_dir.FeedWindow(0.001f, VisionDirection::Left);
        Check(out.state == VisionAimState::Hold && !out.aligned && out.done,
              "5o done true in Hold within tolerance with direction not Center");
    }
    {
        VisionAimRig moves;
        VisionAimOutput out{};
        bool pre_ok = true;
        for (int i = 0; i < 3; ++i) {
            out = moves.FeedWindow(0.03125f, VisionDirection::Left);
            pre_ok = pre_ok && out.set_target && out.state == VisionAimState::WaitSettle && !out.done;
            moves.in.yaw_target = out.target_rad;
        }
        out = moves.FeedWindow(0.03125f, VisionDirection::Left);
        Check(pre_ok && !out.set_target && out.state == VisionAimState::Hold &&
                  out.event == VisionAimEvent::Stopped && out.done,
              "5o done true after three moves give up into Hold");
    }
    {
        VisionAimRig dead;
        dead.in.yaw_target = 10.0;
        dead.in.yaw_min = -10.0;
        dead.in.yaw_max = 10.0;
        VisionAimOutput out = dead.FeedWindow(0.03125f, VisionDirection::Left);
        Check(!out.set_target && out.state == VisionAimState::Hold && out.done &&
                  out.event == VisionAimEvent::Stopped,
              "5o done true after soft-limit give up into Hold");
    }
    {
        VisionAimRig stalled;
        stalled.in.yaw_settled = false;
        VisionAimOutput out{};
        bool wait_ok = true;
        for (int i = 0; i < 801; ++i) {
            out = stalled.Step(10);
            wait_ok = wait_ok && out.state == VisionAimState::WaitSettle && !out.done;
        }
        Check(wait_ok, "5o done stays false during the 8 s settle wait");
        out = stalled.Step(10);
        Check(out.state == VisionAimState::Hold && out.event == VisionAimEvent::Stopped && out.done,
              "5o done true after the 8 s settle timeout enters Hold");
    }
    {
        VisionAimRig zero;
        zero.in.gain = 0.0;
        VisionAimOutput out = zero.Step(10);
        Check(out.state == VisionAimState::WaitSettle && out.done,
              "5o done true immediately when gain is zero");
        VisionAimRig offline;
        offline.in.vision.online = false;
        out = offline.Step(10);
        Check(out.state == VisionAimState::WaitSettle && out.done,
              "5o done true immediately when vision is offline");
        out = offline.Step(10);
        Check(out.done, "5o done stays true while vision remains offline");
    }
    {
        VisionAimRig missing;
        missing.in.vision.has_target = false;
        missing.in.vision.frame.state = 0;
        VisionAimOutput out = missing.Step(0);
        bool early_ok = !out.done;
        for (int i = 0; i < 29; ++i) {
            out = missing.Step(10);
            early_ok = early_ok && !out.done;
        }
        Check(early_ok, "5o done false while no-target duration is below 300 ms");
        out = missing.Step(10);
        Check(out.done, "5o done true at 300 ms of no target");
        missing.SetFrame(0.0f, VisionDirection::Center);
        out = missing.Step(10);
        Check(!out.done, "5o valid target clears the no-target grace timer");
        missing.in.vision.has_target = false;
        missing.in.vision.frame.state = 0;
        bool restarted_ok = true;
        for (int i = 0; i < 29; ++i) {
            out = missing.Step(10);
            restarted_ok = restarted_ok && !out.done;
        }
        Check(restarted_ok && !out.done, "5o no-target grace restarts below 300 ms after recovery");
        out = missing.Step(10);
        Check(out.done, "5o no-target grace reaches 300 ms again after recovery");
    }
    {
        VisionAimRig mismatch;
        mismatch.in.vision.dir_sign_mismatch = true;
        VisionAimOutput out = mismatch.Step(0);
        bool early_ok = !out.done;
        for (int i = 0; i < 29; ++i) {
            out = mismatch.Step(10);
            early_ok = early_ok && !out.done;
        }
        Check(early_ok, "5o done false while dir_sign_mismatch is below 300 ms");
        out = mismatch.Step(10);
        Check(out.done, "5o done true at 300 ms of dir_sign_mismatch");
        mismatch.in.vision.dir_sign_mismatch = false;
        out = mismatch.Step(10);
        Check(!out.done, "5o clearing dir_sign_mismatch resets the grace timer");
    }

    // 2. CommandSalvo(4)：每发等视觉 Hold 再解锁，0.22°（<0.30° 滞环）发间偏移每发拉回。
    {
        VisionAutoIo io;
        io.drift_on_unlock = Radians(0.22);
        DartInventory inventory;
        LaunchSequence sequence(io, inventory);
        Check(sequence.CommandSalvo(4), "5o salvo(4) accepted for vision auto aim");
        const VisionFlowSummary s = RunVisionFlow(io, sequence);
        Check(!sequence.Busy() && sequence.Fault() == SafetyFault::None &&
                  sequence.Shots() == 4 && inventory.Remaining() == 0 && io.unlocks == 4,
              "5o salvo(4) completes with per-shot vision aim and no fault");
        Check(s.vision_aiming_ok && s.aim_entry_errors.size() == 4 &&
                  s.unlock_errors.size() == 4 && s.unlock_states.size() == 4 &&
                  s.aim_durations.size() == 4 && s.aim_ramps.size() == 4,
              "5o salvo(4) enters vision Aim once per shot");
        bool entry_ok = Near(s.aim_entry_errors[0], 0.0, 1e-4) && s.aim_ramps[0] == 0;
        bool drift_ok = true;
        bool corrected_ok = true;
        bool duration_ok = s.aim_durations[0] >= 0.25;
        for (std::size_t i = 1; i < s.aim_entry_errors.size(); ++i) {
            drift_ok = drift_ok && Near(s.aim_entry_errors[i], Radians(0.22), 1e-4) &&
                s.aim_entry_errors[i] > kVisionAimTolerance &&
                s.aim_entry_errors[i] < kVisionAimReacquireRad;
            corrected_ok = corrected_ok && s.aim_ramps[i] >= 1;
            duration_ok = duration_ok && s.aim_durations[i] >= 0.5;
        }
        Check(entry_ok, "5o salvo first shot starts aligned without a ramp");
        Check(drift_ok, "5o salvo inter-shot drift is 0.22 deg inside the 0.30 deg reacquire hysteresis");
        Check(corrected_ok, "5o salvo shots 2..4 each issue a vision correction");
        Check(duration_ok, "5o salvo each shot waits for the vision settle-delay-collect cycle");
        bool error_ok = true;
        bool hold_ok = true;
        for (std::size_t i = 0; i < s.unlock_errors.size(); ++i) {
            error_ok = error_ok && s.unlock_errors[i] <= kVisionAimTolerance + 1e-6;
            hold_ok = hold_ok && s.unlock_states[i] == VisionAimState::Hold;
        }
        Check(error_ok && hold_ok,
              "5o salvo every shot unlocks only in vision Hold within tolerance");
    }

    // 3. CommandFire / CommandFireAndReload / 比赛 CommandSalvo(1) 都等待视觉。
    {
        VisionAutoIo io;
        io.aim_point = io.gain * Radians(0.5);
        DartInventory inventory;
        inventory.ResetManual();
        LaunchSequence sequence(io, inventory);
        Check(sequence.CommandFire(), "5o CommandFire accepted for vision auto aim");
        const VisionFlowSummary s = RunVisionFlow(io, sequence);
        Check(!sequence.Busy() && sequence.Fault() == SafetyFault::None && sequence.Shots() == 1 &&
                  io.unlocks == 1 && s.vision_aiming_ok && s.aim_ramps.size() == 1 &&
                  s.aim_ramps[0] == 1 && s.unlock_errors.size() == 1 &&
                  s.unlock_errors[0] <= kVisionAimTolerance + 1e-6 &&
                  s.unlock_states.size() == 1 && s.unlock_states[0] == VisionAimState::Hold,
              "5o CommandFire waits for vision correction before unlocking");
    }
    {
        VisionAutoIo io;
        io.aim_point = io.gain * Radians(0.5);
        DartInventory inventory;
        LaunchSequence sequence(io, inventory);
        Check(sequence.CommandFireAndReload(), "5o CommandFireAndReload accepted for vision auto aim");
        const VisionFlowSummary s = RunVisionFlow(io, sequence);
        Check(!sequence.Busy() && sequence.Fault() == SafetyFault::None && sequence.Shots() == 1 &&
                  inventory.Remaining() == 3 && io.unlocks == 1 && s.vision_aiming_ok &&
                  s.unlock_errors.size() == 1 &&
                  s.unlock_errors[0] <= kVisionAimTolerance + 1e-6 &&
                  s.unlock_states.size() == 1 && s.unlock_states[0] == VisionAimState::Hold,
              "5o CommandFireAndReload waits for vision before firing and reloads");
    }
    {
        VisionAutoIo io;
        io.aim_point = io.gain * Radians(0.5);
        io.state.competition = true;
        io.state.referee_online = true;
        io.state.gate_open = true;
        io.state.launch_allowed = true;
        DartInventory inventory;
        LaunchSequence sequence(io, inventory);
        Check(sequence.CommandSalvo(1), "5o match CommandSalvo(1) accepted for vision auto aim");
        const VisionFlowSummary s = RunVisionFlow(io, sequence);
        Check(!sequence.Busy() && sequence.Fault() == SafetyFault::None && sequence.Shots() == 1 &&
                  inventory.Remaining() == 3 && io.unlocks == 1 && s.vision_aiming_ok &&
                  s.unlock_errors.size() == 1 &&
                  s.unlock_errors[0] <= kVisionAimTolerance + 1e-6 &&
                  s.unlock_states.size() == 1 && s.unlock_states[0] == VisionAimState::Hold,
              "5o match CommandSalvo(1) waits for vision before unlocking");
    }

    // 4. 回退与防阻塞：离线、无目标 0.3 s、符号矛盾、gain=0、放弃、超时均无故障完成。
    {
        VisionAutoIo io;
        io.online = false;
        DartInventory inventory;
        inventory.ResetManual();
        LaunchSequence sequence(io, inventory);
        Check(sequence.CommandFire(), "5o offline CommandFire accepted");
        const VisionFlowSummary s = RunVisionFlow(io, sequence);
        Check(!sequence.Busy() && sequence.Fault() == SafetyFault::None && sequence.Shots() == 1 &&
                  io.unlocks == 1 && s.vision_aiming_ok && io.vision_ramp_to == 0 &&
                  s.aim_durations.size() == 1 && s.aim_durations[0] <= 0.05,
              "5o offline vision falls back immediately without fault");
    }
    {
        VisionAutoIo io;
        io.has_target = false;
        DartInventory inventory;
        inventory.ResetManual();
        LaunchSequence sequence(io, inventory);
        Check(sequence.CommandFire(), "5o no-target CommandFire accepted");
        const VisionFlowSummary s = RunVisionFlow(io, sequence);
        Check(!sequence.Busy() && sequence.Fault() == SafetyFault::None && sequence.Shots() == 1 &&
                  io.unlocks == 1 && s.vision_aiming_ok && io.vision_ramp_to == 0 &&
                  s.aim_durations.size() == 1 && s.aim_durations[0] >= 0.29 &&
                  s.aim_durations[0] <= 0.35,
              "5o sustained no-target waits the 300 ms grace then fires without fault");
    }
    {
        VisionAutoIo io;
        io.dir_sign_mismatch = true;
        DartInventory inventory;
        inventory.ResetManual();
        LaunchSequence sequence(io, inventory);
        Check(sequence.CommandFire(), "5o mismatch CommandFire accepted");
        const VisionFlowSummary s = RunVisionFlow(io, sequence);
        Check(!sequence.Busy() && sequence.Fault() == SafetyFault::None && sequence.Shots() == 1 &&
                  io.unlocks == 1 && s.vision_aiming_ok && io.vision_ramp_to == 0 &&
                  s.aim_durations.size() == 1 && s.aim_durations[0] >= 0.29 &&
                  s.aim_durations[0] <= 0.35,
              "5o sustained dir_sign_mismatch waits the 300 ms grace then fires without fault");
    }
    {
        VisionAutoIo io;
        io.gain = 0.0;
        io.fixed_yaw_rad = Radians(1.0);
        DartInventory inventory;
        inventory.ResetManual();
        LaunchSequence sequence(io, inventory);
        Check(sequence.CommandFire(), "5o gain=0 CommandFire accepted");
        const VisionFlowSummary s = RunVisionFlow(io, sequence);
        Check(!sequence.Busy() && sequence.Fault() == SafetyFault::None && sequence.Shots() == 1 &&
                  io.unlocks == 1 && s.vision_aiming_ok && io.vision_ramp_to == 0 &&
                  s.aim_durations.size() == 1 && s.aim_durations[0] <= 0.05,
              "5o gain=0 falls back immediately without moving yaw or faulting");
    }
    {
        VisionAutoIo io;
        io.converge = false;
        io.fixed_yaw_rad = Radians(1.0);
        DartInventory inventory;
        inventory.ResetManual();
        LaunchSequence sequence(io, inventory);
        Check(sequence.CommandFire(), "5o give-up CommandFire accepted");
        const VisionFlowSummary s = RunVisionFlow(io, sequence);
        Check(!sequence.Busy() && sequence.Fault() == SafetyFault::None && sequence.Shots() == 1 &&
                  io.unlocks == 1 && s.vision_aiming_ok && io.vision_ramp_to == 3 &&
                  s.aim_durations.size() == 1 && s.aim_durations[0] >= 1.0 &&
                  s.aim_durations[0] < 5.0 && s.unlock_errors.size() == 1 &&
                  s.unlock_errors[0] > kVisionAimTolerance &&
                  s.unlock_states.size() == 1 && s.unlock_states[0] == VisionAimState::Hold,
              "5o three-move vision give-up fires from the current position without fault");
    }
    {
        VisionAutoIo io;
        io.converge = false;
        io.fixed_yaw_rad = Radians(1.0);
        io.yaw_target = 100.0;
        io.yaw_pos = 100.0;
        io.yaw_max = 100.0;
        DartInventory inventory;
        inventory.ResetManual();
        LaunchSequence sequence(io, inventory);
        Check(sequence.CommandFire(), "5o soft-limit CommandFire accepted");
        const VisionFlowSummary s = RunVisionFlow(io, sequence);
        Check(!sequence.Busy() && sequence.Fault() == SafetyFault::None && sequence.Shots() == 1 &&
                  io.unlocks == 1 && s.vision_aiming_ok && io.vision_ramp_to == 0 &&
                  s.aim_durations.size() == 1 && s.aim_durations[0] < 0.5 &&
                  s.unlock_states.size() == 1 && s.unlock_states[0] == VisionAimState::Hold,
              "5o soft-limit give-up fires from the current position without fault");
    }
    {
        VisionAutoIo io;
        io.aim_point = io.gain * Radians(1.0);
        io.yaw_move_ticks = 160;
        DartInventory inventory;
        inventory.ResetManual();
        LaunchSequence sequence(io, inventory);
        Check(sequence.CommandFire(), "5o timeout CommandFire accepted");
        double now = 0.0;
        double aim_start = -1.0;
        double ramp_time = -1.0;
        double unlock_time = -1.0;
        int recorded_unlocks = io.unlocks;
        int prev_ramps = 0;
        bool ramps_after_five = false;
        for (int tick = 0; tick < 60000 && sequence.Busy() && now < 30.0; ++tick) {
            io.Step(now, sequence);
            if (aim_start < 0.0 && std::string(sequence.StepName()) == "瞄准：等 yaw / pitch 到位") {
                aim_start = now;
                io.HoldYawUnsettled(461);
            }
            if (io.vision_ramp_to > prev_ramps) {
                prev_ramps = io.vision_ramp_to;
                ramp_time = now;
                if (now >= 5.0 - 1e-9) { ramps_after_five = true; }
            }
            if (io.unlocks > recorded_unlocks) {
                recorded_unlocks = io.unlocks;
                unlock_time = now;
            }
            now += 0.01;
        }
        Check(!sequence.Busy() && sequence.Fault() == SafetyFault::None && sequence.Shots() == 1 &&
                  io.unlocks == 1,
              "5o vision timeout still fires without NotAimed or Timeout");
        Check(aim_start >= 0.0 && ramp_time >= 0.0 && Near(ramp_time - aim_start, 4.90, 0.05) &&
                  io.vision_ramp_to == 1 && !ramps_after_five,
              "5o vision issues one RampTo at 4.9 s and none after the 5.0 s timeout");
        Check(unlock_time >= aim_start + 6.4 && unlock_time <= aim_start + 6.6,
              "5o after vision timeout the sequence waits for the issued yaw move to settle at 6.5 s");
    }

    // 5. 比赛闸门在 Aim 步中途关闭：FireBlocker 拦 GateClosed，未解锁。
    {
        VisionAutoIo io;
        io.state.competition = true;
        io.state.referee_online = true;
        io.state.gate_open = true;
        io.state.launch_allowed = true;
        DartInventory inventory;
        LaunchSequence sequence(io, inventory);
        Check(sequence.CommandSalvo(1), "5o gate-close scenario accepts match salvo(1)");
        double now = 0.0;
        bool closed_in_aim = false;
        for (int tick = 0; tick < 60000 && sequence.Busy(); ++tick) {
            io.Step(now, sequence);
            if (!closed_in_aim && std::string(sequence.StepName()) == "瞄准：等 yaw / pitch 到位") {
                io.state.gate_open = false;
                closed_in_aim = true;
            }
            now += 0.01;
        }
        Check(closed_in_aim && !sequence.Busy() && sequence.Fault() == SafetyFault::GateClosed &&
                  io.unlocks == 0 && sequence.Shots() == 0,
              "5o gate closing during vision Aim fails GateClosed without unlocking");
    }

    // 6. Cock / Load / Decock / Probe / FetchTest 全程 VisionAiming()==false。
    {
        VisionAutoIo idle_io;
        DartInventory idle_inventory;
        LaunchSequence idle_sequence(idle_io, idle_inventory);
        Check(!idle_sequence.VisionAiming(), "5o idle sequence is not VisionAiming");
    }
    {
        const auto check_no_vision_aiming = [&](VisionAutoIo &io, LaunchSequence &sequence,
                                                bool accepted, const char *label) {
            double now = 0.0;
            bool aiming_seen = false;
            bool disabled_ok = true;
            for (int tick = 0; tick < 20000 && sequence.Busy(); ++tick) {
                io.Step(now, sequence);
                aiming_seen = aiming_seen || sequence.VisionAiming();
                disabled_ok = disabled_ok && io.aim.State() == VisionAimState::Disabled;
                now += 0.01;
            }
            Check(accepted && !sequence.Busy() && sequence.Fault() == SafetyFault::None &&
                      !aiming_seen && disabled_ok,
                  label);
        };
        {
            VisionAutoIo io;
            io.state.latch_state = LatchState::Released;
            io.state.slider = kCockPosition;
            DartInventory inventory;
            inventory.ResetManual();
            Check(inventory.Fire(), "5o non-Aim cock inventory consumed");
            LaunchSequence sequence(io, inventory);
            const bool accepted = sequence.CommandCock();
            check_no_vision_aiming(io, sequence, accepted,
                                   "5o CommandCock never enables VisionAiming");
        }
        {
            VisionAutoIo io;
            DartInventory inventory;
            Check(inventory.Fire(), "5o non-Aim load inventory consumed");
            LaunchSequence sequence(io, inventory);
            const bool accepted = sequence.CommandLoad();
            check_no_vision_aiming(io, sequence, accepted,
                                   "5o CommandLoad never enables VisionAiming");
        }
        {
            VisionAutoIo io;
            DartInventory inventory;
            LaunchSequence sequence(io, inventory);
            const bool accepted = sequence.CommandDecock();
            check_no_vision_aiming(io, sequence, accepted,
                                   "5o CommandDecock never enables VisionAiming");
        }
        {
            VisionAutoIo io;
            io.state.latch_state = LatchState::Unknown;
            DartInventory inventory;
            LaunchSequence sequence(io, inventory);
            const bool accepted = sequence.CommandProbe();
            check_no_vision_aiming(io, sequence, accepted,
                                   "5o CommandProbe never enables VisionAiming");
        }
        {
            VisionAutoIo io;
            DartInventory inventory;
            inventory.ResetManual();
            LaunchSequence sequence(io, inventory);
            const bool accepted = sequence.CommandFetchTest();
            check_no_vision_aiming(io, sequence, accepted,
                                   "5o CommandFetchTest never enables VisionAiming");
        }
    }
}

struct TensionAimRig {
    TensionAim aim;
    TensionAimInput in{};
    std::uint32_t now_ms = 0;
    std::uint32_t left_samples = 1, right_samples = 1;
    TensionAimRig() {
        in.allow = true;
        in.target_n = 165.0;
        in.tolerance_n = 1.5;
        in.gain_m_per_n = 0.0025;
        in.force_left_n = 160.0;
        in.force_right_n = 160.0;
        in.left_valid = true;
        in.right_valid = true;
        in.left_samples = left_samples;
        in.right_samples = right_samples;
        in.left_age_ms = 0;
        in.right_age_ms = 0;
        in.pitch_settled = true;
        in.pitch_pos = 0.050;
        in.pitch_target = 0.050;
        in.pitch_min = -0.075;
        in.pitch_max = 0.095;
    }
    TensionAimOutput Step(std::uint32_t delta_ms = 10) {
        now_ms += delta_ms;
        in.now_ms = now_ms;
        return aim.Update(in);
    }
    TensionAimOutput Sample(double left, double right, std::uint32_t delta_ms = 10) {
        ++left_samples;
        ++right_samples;
        in.left_samples = left_samples;
        in.right_samples = right_samples;
        in.force_left_n = left;
        in.force_right_n = right;
        in.left_age_ms = 0;
        in.right_age_ms = 0;
        return Step(delta_ms);
    }
};

TensionAimOutput RunConfirmToCollect(TensionAimRig &rig) {
    rig.Step(10);
    rig.Step(100);
    return rig.Step(200);
}

void TestFiveQ() {
    // 1. 参数 48..50 默认值、范围、SchemaHash 与 5r 写参白名单/序号。
    {
        TunableParamStore store;
        Check(store.Count() == 41 && store.Count() <= 64,
              "5q param table has 41 entries and fits 64 slots");
        Check(store.FindDesc(47) == nullptr, "5q param 47 stays reserved and unimplemented");
        const ParamDesc *target = store.FindDesc(48);
        const ParamDesc *tol = store.FindDesc(49);
        const ParamDesc *gain = store.FindDesc(50);
        Check(target != nullptr && target->id == ParamId::TensionTargetN &&
                  Near(target->default_val, 0.0) && Near(target->min_val, 0.0) &&
                  Near(target->max_val, 230.0) && target->clamp_on_oob,
              "5q param 48 TensionTargetN defaults to 0 and clamps to 0..230");
        Check(tol != nullptr && tol->id == ParamId::TensionAimToleranceN &&
                  Near(tol->default_val, 1.5) && Near(tol->min_val, 0.5) &&
                  Near(tol->max_val, 10.0) && tol->clamp_on_oob,
              "5q param 49 TensionAimToleranceN defaults to 1.5 and clamps to 0.5..10");
        Check(gain != nullptr && gain->id == ParamId::TensionPitchGain &&
                  Near(gain->default_val, 0.0025, 1e-7) && Near(gain->min_val, 0.0) &&
                  Near(gain->max_val, 0.010, 1e-7) && gain->clamp_on_oob,
              "5q param 50 TensionPitchGain defaults to 0.0025 and clamps to 0..0.010");
        Check(store.SchemaHash() != 2350189297u && store.SchemaHash() != 0,
              "5q new params change the schema hash from the 5m table");
        float val = 0;
        Check(store.GetParam(48, val) && Near(val, 0.0) &&
                  store.GetParam(49, val) && Near(val, 1.5) &&
                  store.GetParam(50, val) && Near(val, 0.0025, 1e-7),
              "5q tension params read back the defaults");

        ParamWriteGate flat;
        flat.mode = Mode::Manual;
        flat.group = ManualGroup::Slider;
        flat.latch_state = LatchState::Latched;
        float actual = 0;
        Check(store.SetParam(49, 2.0f, flat, actual) == ParamAckStatus::Ok && Near(actual, 2.0) &&
                  store.SetParam(50, 0.003f, flat, actual) == ParamAckStatus::Ok &&
                  Near(actual, 0.003, 1e-6) &&
                  store.CommitSwap(flat) && Near(store.Active().tension_aim_tolerance_n, 2.0) &&
                  Near(store.Active().tension_pitch_gain, 0.003, 1e-6) &&
                  store.ActiveTensionSeq() == 0,
              "5r 49/50 writable and committable while latched without bumping tension sequence");

        ParamWriteGate base;
        base.mode = Mode::Manual;
        base.group = ManualGroup::Slider;
        base.latch_state = LatchState::Latched;
        Check(store.SetParam(48, 175.0f, base, actual) == ParamAckStatus::ForbiddenState,
              "5r nonzero 48 rejected in manual Slider group even when latched");
        ParamWriteGate ai;
        ai.mode = Mode::Manual;
        ai.group = ManualGroup::Aim;
        ai.latch_state = LatchState::Latched;
        Check(store.SetParam(48, 175.0f, ai, actual) == ParamAckStatus::Ok && Near(actual, 175.0) &&
                  store.CommitSwap(ai) && Near(store.Active().tension_target_n, 175.0) &&
                  store.ActiveTensionSeq() == 1,
              "5r nonzero 48 writable in latched manual Aim and bumps the sequence");
        Check(store.SetParam(48, 160.0f, ai, actual) == ParamAckStatus::Ok &&
                  store.CommitSwap(ai) && Near(store.Active().tension_target_n, 160.0) &&
                  store.ActiveTensionSeq() == 2,
              "5r second 48 write increments the sequence again");

        const auto expect_48_forbidden = [&](const char *label, auto mutate) {
            ParamWriteGate g = ai;
            mutate(g);
            Check(store.SetParam(48, 175.0f, g, actual) == ParamAckStatus::ForbiddenState, label);
        };
        expect_48_forbidden("5r nonzero 48 rejected when Released",
                            [](ParamWriteGate &g) { g.latch_state = LatchState::Released; });
        expect_48_forbidden("5r nonzero 48 rejected when Unknown",
                            [](ParamWriteGate &g) { g.latch_state = LatchState::Unknown; });
        expect_48_forbidden("5r nonzero 48 rejected in manual Loading group",
                            [](ParamWriteGate &g) { g.group = ManualGroup::Loading; });
        expect_48_forbidden("5r nonzero 48 rejected in manual Slider group",
                            [](ParamWriteGate &g) { g.group = ManualGroup::Slider; });
        expect_48_forbidden("5r nonzero 48 rejected in Powerless",
                            [](ParamWriteGate &g) { g.mode = Mode::Powerless; });
        expect_48_forbidden("5r nonzero 48 rejected in Automatic",
                            [](ParamWriteGate &g) { g.mode = Mode::Automatic; });
        expect_48_forbidden("5r nonzero 48 rejected on fault",
                            [](ParamWriteGate &g) { g.fault = SafetyFault::Timeout; });
        expect_48_forbidden("5r nonzero 48 rejected while busy", [](ParamWriteGate &g) { g.busy = true; });
        expect_48_forbidden("5r nonzero 48 rejected with estop", [](ParamWriteGate &g) { g.estop = true; });
        expect_48_forbidden("5r nonzero 48 rejected with match_override",
                            [](ParamWriteGate &g) { g.match_override = true; });
        expect_48_forbidden("5r nonzero 48 rejected when slider_must_hold",
                            [](ParamWriteGate &g) { g.slider_must_hold = true; });
        Check(store.ActiveTensionSeq() == 2 && !store.PendingSwap(),
              "5r rejected 48 writes do not change active sequence or pending swap");
        Check(store.SetParam(21, 0.1f, ai, actual) == ParamAckStatus::ForbiddenState &&
                  store.SetParam(10, 0.1f, ai, actual) == ParamAckStatus::ForbiddenState,
              "5r ordinary params still rejected while latched");

        ParamWriteGate stop = ai;
        stop.mode = Mode::Powerless;
        stop.group = ManualGroup::Slider;
        stop.latch_state = LatchState::Latched;
        Check(store.SetParam(48, 0.0f, stop, actual) == ParamAckStatus::Ok && Near(actual, 0.0) &&
                  store.CommitSwap(stop) && Near(store.Active().tension_target_n, 0.0) &&
                  store.ActiveTensionSeq() == 3,
              "5r 48=0 stop is allowed from Powerless Slider and commits via tension-only gate");
        ParamWriteGate stop_slider = ai;
        stop_slider.group = ManualGroup::Slider;
        Check(store.SetParam(48, 0.0f, stop_slider, actual) == ParamAckStatus::Ok &&
                  store.CommitSwap(stop_slider) && store.ActiveTensionSeq() == 4,
              "5r 48=0 stop is allowed from latched manual Slider group");
        Check(store.SetParam(49, 2.5f, ai, actual) == ParamAckStatus::Ok &&
                  store.CommitSwap(ai) && Near(store.Active().tension_aim_tolerance_n, 2.5) &&
                  store.ActiveTensionSeq() == 4,
              "5r 49/50 tuning while latched keeps the sequence unchanged");
        Check(store.ResetAll(ai) == ParamAckStatus::ForbiddenState,
              "5r ResetAll remains rejected while latched");
        Check(store.SetParam(48, 180.0f, ai, actual) == ParamAckStatus::Ok &&
                  store.CommitSwap(ai) && store.ActiveTensionSeq() == 5 &&
                  store.ResetAll(ai) == ParamAckStatus::ForbiddenState,
              "5r ResetAll stays rejected after re-arming target while latched");
        ParamWriteGate idle;
        idle.mode = Mode::Manual;
        idle.group = ManualGroup::Slider;
        idle.latch_state = LatchState::Released;
        Check(store.SetParam(21, 0.1f, idle, actual) == ParamAckStatus::Ok &&
                  store.CommitSwap(idle),
              "5r ordinary params remain writable in unlatched manual");
        Check(store.ResetAll(idle) == ParamAckStatus::Ok && store.CommitSwap(idle) &&
                  Near(store.Active().tension_target_n, 0.0) &&
                  Near(store.Active().tension_aim_tolerance_n, 1.5) &&
                  Near(store.Active().tension_pitch_gain, 0.0025, 1e-7),
              "5r ResetAll restores defaults in unlatched manual");
    }
    {
        TunableParamStore store;
        ParamWriteGate latched;
        latched.mode = Mode::Manual;
        latched.group = ManualGroup::Aim;
        latched.latch_state = LatchState::Latched;
        ParamWriteGate plain;
        plain.mode = Mode::Manual;
        plain.group = ManualGroup::Aim;
        plain.latch_state = LatchState::Released;
        float actual = 0;
        Check(store.SetParam(48, 500.0f, latched, actual) == ParamAckStatus::Clamped &&
                  Near(actual, 230.0) && store.CommitSwap(latched) &&
                  Near(store.Active().tension_target_n, 230.0) && store.ActiveTensionSeq() == 1,
              "5r param 48 clamps high writes in latched manual Aim");
        Check(store.SetParam(48, -5.0f, latched, actual) == ParamAckStatus::Clamped &&
                  Near(actual, 0.0) && store.CommitSwap(latched) &&
                  Near(store.Active().tension_target_n, 0.0) && store.ActiveTensionSeq() == 2,
              "5r param 48 clamps negative writes to stop");
        Check(store.SetParam(49, 0.1f, plain, actual) == ParamAckStatus::Clamped && Near(actual, 0.5) &&
                  store.SetParam(49, 20.0f, plain, actual) == ParamAckStatus::Clamped && Near(actual, 10.0) &&
                  store.SetParam(50, 0.1f, plain, actual) == ParamAckStatus::Clamped && Near(actual, 0.010, 1e-6) &&
                  store.SetParam(50, -1.0f, plain, actual) == ParamAckStatus::Clamped && Near(actual, 0.0) &&
                  store.CommitSwap(plain),
              "5r params 49/50 clamp out-of-range writes in unlatched manual");
        Check(store.SetParam(47, 1.0f, plain, actual) == ParamAckStatus::UnknownParam,
              "5r reserved param 47 is rejected as unknown");
    }
}

AxisConfig TensionPitchAxisConfig() {
    AxisConfig config{kM3508Ratio * kEncoderRange / kPitchLead, kPitchBottom, kPitchTopLimit,
                      kPitchTop, kPitchHomeSpeed, kHomeRetreat, 0.001, 1, kPitchCurrentCap,
                      16384, kPitchPos, kPitchSpeed};
    config.home_current_fraction = kPitchHomeCurrentFraction;
    config.home_stall_time = kPitchHomeStallTime;
    config.home_seek_limit = kPitchHomeSeekLimit;
    config.hold_on_release = true;
    return config;
}

struct TensionAimPlant {
    TensionAim aim;
    TensionAimInput in{};
    std::uint32_t now_ms = 0;
    std::uint32_t left_samples = 1, right_samples = 1;
    std::uint32_t last_sample_ms = 0;
    double pitch_pos = 0.050;
    double pitch_target_ramp = 0.050;
    double ramp_end = 0.050;
    double ramp_rate = 0;
    bool ramp_active = false;
    bool holding = true;
    double force_at_ref_n = 164.8;
    double drift_n = 0;
    static constexpr double kSpringNPerM = 330.0;
    TensionAimPlant() {
        in.allow = true;
        in.target_n = 179.5;
        in.tolerance_n = 1.5;
        in.gain_m_per_n = 0.0025;
        in.left_valid = true;
        in.right_valid = true;
        in.left_samples = left_samples;
        in.right_samples = right_samples;
        in.left_age_ms = 0;
        in.right_age_ms = 0;
        in.pitch_min = kPitchBottom;
        in.pitch_max = kPitchTopLimit;
        in.pitch_settled = true;
        UpdateForceSample();
        in.pitch_pos = pitch_pos;
        in.pitch_target = pitch_target_ramp;
    }
    void SetInitial(double pitch, double force_at_ref, double target_n) {
        pitch_pos = pitch;
        pitch_target_ramp = pitch;
        ramp_end = pitch;
        ramp_rate = 0;
        ramp_active = false;
        holding = true;
        force_at_ref_n = force_at_ref;
        drift_n = 0;
        in.target_n = target_n;
        UpdateForceSample();
        in.pitch_pos = pitch;
        in.pitch_target = pitch;
        in.pitch_settled = true;
    }
    double PhysicalForce() const {
        return force_at_ref_n + (0.050 - pitch_pos) * kSpringNPerM + drift_n;
    }
    void UpdateForceSample() {
        const double f = PhysicalForce();
        const long raw_l = std::lround(f / kTensionNPerRaw - kTensionLeftZeroRaw);
        const long raw_r = std::lround(f / kTensionNPerRaw - kTensionRightZeroRaw);
        in.force_left_n = (raw_l + kTensionLeftZeroRaw) * kTensionNPerRaw;
        in.force_right_n = (raw_r + kTensionRightZeroRaw) * kTensionNPerRaw;
    }
    void ApplyTrackRamp(double target, double rate) {
        if (ramp_active && ramp_rate > 0.0) {
            ramp_end = Clamp(target, kPitchBottom, kPitchTopLimit);
            ramp_rate = rate;
        } else {
            pitch_target_ramp = pitch_pos;
            ramp_end = Clamp(target, kPitchBottom, kPitchTopLimit);
            ramp_rate = rate;
            ramp_active = true;
        }
        holding = false;
    }
    void ApplyHold() {
        pitch_target_ramp = pitch_pos;
        ramp_end = pitch_pos;
        ramp_rate = 0;
        ramp_active = false;
        holding = true;
    }
    TensionAimOutput Step() {
        now_ms += 10;
        if (ramp_active) {
            pitch_target_ramp += Clamp(ramp_end - pitch_target_ramp, -ramp_rate * 0.01, ramp_rate * 0.01);
            pitch_pos = pitch_target_ramp;
        }
        if (now_ms - last_sample_ms >= 150) {
            last_sample_ms = now_ms;
            ++left_samples;
            ++right_samples;
            UpdateForceSample();
        }
        in.now_ms = now_ms;
        in.left_samples = left_samples;
        in.right_samples = right_samples;
        in.left_age_ms = now_ms - last_sample_ms;
        in.right_age_ms = now_ms - last_sample_ms;
        in.pitch_pos = pitch_pos;
        in.pitch_target = pitch_target_ramp;
        const double velocity = ramp_active && std::fabs(ramp_end - pitch_target_ramp) > 1e-12 ?
            ramp_rate : 0.0;
        in.pitch_settled = std::fabs(pitch_pos - ramp_end) < kPitchTolerance &&
            velocity < kPitchVelocityTolerance;
        const TensionAimOutput out = aim.Update(in);
        if (out.track_target) { ApplyTrackRamp(out.target_m, out.speed_mps); }
        if (out.stop_hold) { ApplyHold(); }
        return out;
    }
};

void TestFiveR() {
    // 1. TrackRamp 连续斜坡与 RampTo 语义。
    {
        MotorAxis axis(TensionPitchAxisConfig());
        axis.Feedback(0, 0);
        Check(axis.HomeAt(0.050), "5r pitch axis homed at 0.050 m for TrackRamp test");
        axis.Feedback(axis.PositionToCounts(0.050), 0);
        Check(axis.RampTo(0.0, 0.010) && Near(axis.Target(), 0.050),
              "5r RampTo still starts from the current position");
        axis.Update(0.1, true, true);
        const double first_target = axis.Target();
        Check(Near(first_target, 0.049), "5r RampTo advances at the requested rate");
        Check(axis.TrackRamp(0.030, 0.020), "5r TrackRamp accepts an active ramp update");
        Check(Near(axis.Target(), first_target),
              "5r TrackRamp does not reset the current ramp target");
        Check(axis.Jog(0), "5r Jog(0) is accepted during a track ramp");
        Check(Near(axis.Target(), first_target), "5r Jog(0) does not disturb the ramp target");
        axis.Update(0.1, true, true);
        Check(Near(axis.Target(), first_target - 0.002),
              "5r TrackRamp keeps moving smoothly with the updated rate");
        const double before_retarget = axis.Target();
        Check(axis.TrackRamp(0.010, 0.005), "5r TrackRamp accepts another endpoint update");
        Check(Near(axis.Target(), before_retarget),
              "5r repeated TrackRamp keeps the target continuous");
        axis.Update(0.1, true, true);
        Check(Near(axis.Target(), before_retarget - 0.0005),
              "5r repeated TrackRamp uses the new rate without backtracking");
        Check(axis.RampTo(0.040, 0.010) && Near(axis.Target(), 0.050),
              "5r RampTo still restarts from the current position");
        axis.Update(0.1, true, true);
        Check(Near(axis.Target(), 0.049), "5r RampTo advances toward its new endpoint");
        Check(!axis.TrackRamp(kNan, 0.01) && !axis.TrackRamp(0.02, 0.0) &&
                  !axis.TrackRamp(0.02, -1.0),
              "5r TrackRamp rejects invalid target or rate");
        Check(axis.TrackRamp(10.0, 0.5), "5r TrackRamp clamps an above-limit endpoint");
        for (int i = 0; i < 2000; ++i) {
            axis.Feedback(axis.PositionToCounts(axis.Target()), 0);
            axis.Update(0.1, true, true);
        }
        Check(Near(axis.Target(), axis.Maximum()),
              "5r TrackRamp stops at the upper soft limit");
        Check(axis.TrackRamp(-10.0, 0.5), "5r TrackRamp clamps a below-limit endpoint");
        for (int i = 0; i < 2000; ++i) {
            axis.Feedback(axis.PositionToCounts(axis.Target()), 0);
            axis.Update(0.1, true, true);
        }
        Check(Near(axis.Target(), axis.Minimum()),
              "5r TrackRamp stops at the lower soft limit");
        MotorAxis unhomed(TensionPitchAxisConfig());
        Check(!unhomed.TrackRamp(0.02, 0.01), "5r TrackRamp rejects an unhomed axis");
    }

    // 2. 上膛门控与单次武装纯逻辑。
    {
        TensionGateInput gate;
        gate.pitch_installed = true;
        gate.pitch_homed = true;
        gate.pitch_homing = false;
        gate.mode = Mode::Manual;
        gate.group = ManualGroup::Aim;
        gate.pitch_rate = 0.0;
        gate.latch_state = LatchState::Latched;
        gate.sequence_busy = false;
        gate.slider_must_hold = false;
        gate.fault = SafetyFault::None;
        gate.estop = false;
        gate.match_override = false;
        gate.leave_manual = false;
        gate.remote_online = true;
        gate.target_n = 175.0;
        gate.gain_m_per_n = 0.0025;
        Check(TensionGateOk(gate), "5r gate passes in latched manual Aim with stick centered");
        const auto reject_gate = [&](const char *label, auto mutate) {
            TensionGateInput g = gate;
            mutate(g);
            Check(!TensionGateOk(g), label);
        };
        reject_gate("5r gate rejects pitch not installed",
                    [](TensionGateInput &g) { g.pitch_installed = false; });
        reject_gate("5r gate rejects pitch not homed",
                    [](TensionGateInput &g) { g.pitch_homed = false; });
        reject_gate("5r gate rejects pitch homing", [](TensionGateInput &g) { g.pitch_homing = true; });
        reject_gate("5r gate rejects Automatic mode", [](TensionGateInput &g) { g.mode = Mode::Automatic; });
        reject_gate("5r gate rejects Powerless mode", [](TensionGateInput &g) { g.mode = Mode::Powerless; });
        reject_gate("5r gate rejects Slider group", [](TensionGateInput &g) { g.group = ManualGroup::Slider; });
        reject_gate("5r gate rejects Loading group", [](TensionGateInput &g) { g.group = ManualGroup::Loading; });
        reject_gate("5r gate rejects pitch stick input", [](TensionGateInput &g) { g.pitch_rate = 0.01; });
        reject_gate("5r gate rejects Released latch",
                    [](TensionGateInput &g) { g.latch_state = LatchState::Released; });
        reject_gate("5r gate rejects Unknown latch",
                    [](TensionGateInput &g) { g.latch_state = LatchState::Unknown; });
        reject_gate("5r gate rejects busy sequence",
                    [](TensionGateInput &g) { g.sequence_busy = true; });
        reject_gate("5r gate rejects slider hold",
                    [](TensionGateInput &g) { g.slider_must_hold = true; });
        reject_gate("5r gate rejects fault", [](TensionGateInput &g) { g.fault = SafetyFault::Timeout; });
        reject_gate("5r gate rejects estop", [](TensionGateInput &g) { g.estop = true; });
        reject_gate("5r gate rejects match override",
                    [](TensionGateInput &g) { g.match_override = true; });
        reject_gate("5r gate rejects leave_manual",
                    [](TensionGateInput &g) { g.leave_manual = true; });
        reject_gate("5r gate rejects remote offline",
                    [](TensionGateInput &g) { g.remote_online = false; });
        reject_gate("5r gate rejects zero target", [](TensionGateInput &g) { g.target_n = 0.0; });
        reject_gate("5r gate rejects zero gain", [](TensionGateInput &g) { g.gain_m_per_n = 0.0; });

        bool armed = false;
        std::uint32_t seq = 0;
        Check(!TensionArmAllow(armed, true),
              "5r unarmed tension loop stays disabled even with gate ok");
        TensionArmOnSeqChange(armed, seq, 1, 175.0);
        Check(armed && seq == 1 && TensionArmAllow(armed, true),
              "5r writing 48 arms the loop when gate ok");
        TensionArmOnSeqChange(armed, seq, 1, 175.0);
        Check(armed && seq == 1 && TensionArmAllow(armed, true),
              "5r parameter commits without a new 48 sequence keep armed");
        Check(!TensionArmAllow(armed, false) && !armed, "5r gate fall clears arming");
        TensionArmOnSeqChange(armed, seq, 1, 175.0);
        Check(!armed && !TensionArmAllow(armed, true),
              "5r re-satisfied gate does not auto-start without a new 48 write");
        TensionArmOnSeqChange(armed, seq, 2, 175.0);
        Check(armed && seq == 2 && TensionArmAllow(armed, true),
              "5r a new 48 sequence re-arms after gate drop");
        TensionArmOnSeqChange(armed, seq, 3, 0.0);
        Check(!armed && seq == 3 && !TensionArmAllow(armed, true),
              "5r stopping with 48=0 clears arming");
        TensionArmOnSeqChange(armed, seq, 4, 175.0);
        Check(armed && seq == 4, "5r a new target arms again");
    }

    // 3. TensionAim 连续调节基础：失能/方向/限速/EMA。
    {
        TensionAimRig off;
        off.in.allow = false;
        TensionAimOutput out = off.Step(10);
        Check(out.state == TensionAimState::Disabled && !out.track_target && !out.stop_hold,
              "5r allow=false stays Disabled with no output");
        off.in.allow = true;
        out = off.Step(10);
        Check(out.state == TensionAimState::Track && !out.track_target && !out.stop_hold,
              "5r allow=true enters Track without immediate action");
        TensionAimRig zero_target;
        zero_target.in.target_n = 0.0;
        out = zero_target.Step(10);
        Check(out.state == TensionAimState::Disabled && !out.track_target,
              "5r target 0 disables the loop");
        TensionAimRig zero_gain;
        zero_gain.in.gain_m_per_n = 0.0;
        out = zero_gain.Step(10);
        Check(out.state == TensionAimState::Disabled && !out.track_target,
              "5r gain 0 disables the loop");
    }
    {
        TensionAimRig down;
        down.Step(10);
        TensionAimOutput out = down.Sample(160.0, 160.0);
        Check(out.track_target && !out.stop_hold && out.state == TensionAimState::Track &&
                  Near(out.target_m, 0.0375) && Near(out.speed_mps, 0.00625) &&
                  out.target_m < down.in.pitch_pos,
              "5r target above measured drives pitch down proportionally");
        TensionAimRig up;
        up.in.target_n = 155.0;
        up.Step(10);
        out = up.Sample(160.0, 160.0);
        Check(out.track_target && out.state == TensionAimState::Track &&
                  Near(out.target_m, 0.0625) && out.target_m > up.in.pitch_pos,
              "5r target below measured drives pitch up proportionally");
        TensionAimRig lead;
        lead.in.target_n = 100.0;
        lead.Step(10);
        out = lead.Sample(200.0, 200.0);
        Check(out.track_target && Near(out.target_m, 0.075) &&
                  Near(out.speed_mps, kTensionPitchSpeed),
              "5r large error limits target lead to 25 mm and speed to 10 mm/s");
        TensionAimRig slow;
        slow.in.tolerance_n = 0.5;
        slow.in.target_n = 161.0;
        slow.Step(10);
        out = slow.Sample(160.0, 160.0);
        Check(out.track_target && Near(out.speed_mps, kTensionTrackMinSpeed),
              "5r small error clamps speed to the 1.5 mm/s minimum");
        TensionAimRig ema;
        ema.Step(10);
        ema.Sample(160.0, 160.0);
        out = ema.Sample(170.0, 170.0);
        Check(out.stop_hold && out.state == TensionAimState::Confirm && !out.track_target,
              "5r EMA smooths the second sample into tolerance and enters Confirm");
    }

    // 4. 终点确认、Hold 不追蠕变。
    {
        TensionAimRig rig;
        rig.Step(10);
        TensionAimOutput out = rig.Sample(164.0, 164.0);
        Check(out.stop_hold && out.state == TensionAimState::Confirm && !out.track_target,
              "5r error inside tolerance stops and enters Confirm");
        out = rig.Step(99);
        Check(out.state == TensionAimState::Confirm && !out.stop_hold && !out.track_target,
              "5r Confirm stable timer starts on the first settled tick");
        out = rig.Step(100);
        Check(out.state == TensionAimState::Confirm && !out.stop_hold && !out.track_target,
              "5r Confirm 100 ms settled enters the delay phase");
        out = rig.Step(199);
        Check(out.state == TensionAimState::Confirm && !out.stop_hold && !out.track_target,
              "5r Confirm stays in delay before 200 ms");
        out = rig.Step(1);
        Check(out.state == TensionAimState::Confirm && !out.stop_hold && !out.track_target,
              "5r Confirm 200 ms delay starts collecting fresh samples");
        out = rig.Sample(163.0, 163.0);
        out = rig.Sample(165.0, 165.0);
        out = rig.Sample(164.0, 164.0);
        Check(out.stop_hold && out.state == TensionAimState::Hold &&
                  out.event == TensionAimEvent::Reached && !out.track_target,
              "5r Confirm three-frame average within tolerance reports Reached in Hold");
        bool hold_ok = true;
        for (int i = 0; i < 40; ++i) {
            out = rig.Sample(161.0, 161.0, 100);
            hold_ok = hold_ok && out.state == TensionAimState::Hold && !out.track_target &&
                !out.stop_hold && out.event == TensionAimEvent::None;
        }
        Check(hold_ok, "5r Hold ignores a -3 N drift and never chases it");
        rig.aim.Reset();
        out = rig.Step(10);
        out = rig.Sample(161.0, 161.0);
        Check(out.track_target && out.state == TensionAimState::Track &&
                  out.target_m < rig.in.pitch_pos,
              "5r Reset re-enables correction after Hold");
    }

    // 5. 终点确认补调、确认限位与未停稳超时。
    {
        TensionAimRig rig;
        rig.Step(10);
        TensionAimOutput out = rig.Sample(164.0, 164.0);
        Check(out.state == TensionAimState::Confirm, "5r refine rig enters Confirm once");
        RunConfirmToCollect(rig);
        for (int i = 0; i < 3; ++i) { out = rig.Sample(175.0, 175.0); }
        Check(out.state == TensionAimState::Track && !out.track_target &&
                  out.event == TensionAimEvent::None && !out.stop_hold,
              "5r Confirm outside tolerance refines back to Track without stopping");
        out = rig.Sample(164.0, 164.0);
        Check(out.stop_hold && out.state == TensionAimState::Confirm,
              "5r first refinement returns to Confirm");
        RunConfirmToCollect(rig);
        for (int i = 0; i < 3; ++i) { out = rig.Sample(175.0, 175.0); }
        Check(out.state == TensionAimState::Track && out.event == TensionAimEvent::None,
              "5r second refinement returns to Track");
        out = rig.Sample(164.0, 164.0);
        Check(out.state == TensionAimState::Confirm, "5r third Confirm entered");
        RunConfirmToCollect(rig);
        for (int i = 0; i < 3; ++i) { out = rig.Sample(175.0, 175.0); }
        Check(out.stop_hold && out.state == TensionAimState::Hold &&
                  out.event == TensionAimEvent::Stopped,
              "5r third confirmation failure reports Stopped in Hold");

        TensionAimRig limit_confirm;
        limit_confirm.in.target_n = 165.0;
        limit_confirm.in.pitch_pos = 0.0948;
        limit_confirm.Step(10);
        out = limit_confirm.Sample(164.0, 164.0);
        Check(out.state == TensionAimState::Confirm,
              "5r Confirm limit rig enters Confirm near +95 mm");
        RunConfirmToCollect(limit_confirm);
        for (int i = 0; i < 3; ++i) { out = limit_confirm.Sample(170.0, 170.0); }
        Check(out.stop_hold && out.state == TensionAimState::Hold &&
                  out.event == TensionAimEvent::LimitHit,
              "5r Confirm average beyond tolerance at +95 mm reports LimitHit");

        TensionAimRig stuck;
        stuck.Step(10);
        out = stuck.Sample(164.0, 164.0);
        stuck.in.pitch_settled = false;
        bool stopped = false;
        int steps = 0;
        for (int i = 0; i < 60 && !stopped; ++i) {
            out = stuck.Sample(164.0, 164.0, 100);
            if (out.event == TensionAimEvent::Stopped) {
                stopped = out.stop_hold && out.state == TensionAimState::Hold &&
                    !out.track_target;
                steps = i + 1;
            } else {
                Check(out.state == TensionAimState::Confirm && !out.stop_hold &&
                          out.event == TensionAimEvent::None,
                      "5r Confirm unsettled stays in Confirm before 4 s");
            }
        }
        Check(stopped && steps == 41, "5r Confirm unsettled over 4 s reports Stopped");
    }

    // 6. 软限位、测力失效、样本超时与 25 s 总超时。
    {
        TensionAimRig high;
        high.in.target_n = 161.4;
        high.in.pitch_pos = 0.095;
        high.Step(10);
        TensionAimOutput out = high.Sample(200.0, 200.0);
        Check(out.stop_hold && out.state == TensionAimState::Hold &&
                  out.event == TensionAimEvent::LimitHit && !out.track_target,
              "5r 15 m target needing less force at +95 mm reports LimitHit");
        TensionAimRig low;
        low.in.target_n = 161.4;
        low.in.pitch_pos = -0.075;
        low.Step(10);
        out = low.Sample(100.0, 100.0);
        Check(out.stop_hold && out.state == TensionAimState::Hold &&
                  out.event == TensionAimEvent::LimitHit && !out.track_target,
              "5r need-increase at -75 mm reports LimitHit without motion");
        bool hold_stays = true;
        for (int i = 0; i < 10; ++i) {
            out = high.Sample(200.0, 200.0);
            hold_stays = hold_stays && out.state == TensionAimState::Hold &&
                !out.track_target && !out.stop_hold && out.event == TensionAimEvent::None;
        }
        Check(hold_stays, "5r LimitHit Hold stays stopped");
    }
    {
        const auto check_stale = [](const char *label, auto mutate, bool confirm) {
            TensionAimRig rig;
            rig.Step(10);
            if (confirm) { rig.Sample(164.0, 164.0); } else { rig.Sample(160.0, 160.0); }
            mutate(rig.in);
            const TensionAimOutput out = rig.Step(10);
            Check(out.stop_hold && out.state == TensionAimState::Hold &&
                      out.event == TensionAimEvent::SensorStale && !out.track_target,
                  label);
        };
        check_stale("5r Track invalid left sensor reports SensorStale",
                    [](TensionAimInput &in) { in.left_valid = false; }, false);
        check_stale("5r Track invalid right sensor reports SensorStale",
                    [](TensionAimInput &in) { in.right_valid = false; }, false);
        check_stale("5r Track zero left samples reports SensorStale",
                    [](TensionAimInput &in) { in.left_samples = 0; }, false);
        check_stale("5r Track zero right samples reports SensorStale",
                    [](TensionAimInput &in) { in.right_samples = 0; }, false);
        check_stale("5r Track stale left age over 500 ms reports SensorStale",
                    [](TensionAimInput &in) { in.left_age_ms = kTensionAimFreshMs + 1; }, false);
        check_stale("5r Track stale right age over 500 ms reports SensorStale",
                    [](TensionAimInput &in) { in.right_age_ms = kTensionAimFreshMs + 1; }, false);
        check_stale("5r Confirm invalid sensor reports SensorStale",
                    [](TensionAimInput &in) { in.right_valid = false; }, true);
        TensionAimRig age;
        age.Step(10);
        age.Sample(160.0, 160.0);
        age.in.left_age_ms = kTensionAimFreshMs;
        age.in.right_age_ms = kTensionAimFreshMs;
        TensionAimOutput out = age.Step(10);
        Check(out.state == TensionAimState::Track && out.event == TensionAimEvent::None &&
                  !out.stop_hold,
              "5r 500 ms sample age is still accepted");
        age.in.left_age_ms = kTensionAimFreshMs + 1;
        out = age.Step(10);
        Check(out.stop_hold && out.state == TensionAimState::Hold &&
                  out.event == TensionAimEvent::SensorStale,
              "5r 501 ms sample age reports SensorStale");
        TensionAimRig timeout;
        timeout.Step(10);
        timeout.Sample(160.0, 160.0);
        out = timeout.Step(kTensionSampleTimeoutMs);
        Check(out.state == TensionAimState::Track && out.event == TensionAimEvent::None &&
                  !out.stop_hold,
              "5r exactly 1200 ms without a new sample pair still tracks");
        out = timeout.Step(1);
        Check(out.stop_hold && out.state == TensionAimState::Hold &&
                  out.event == TensionAimEvent::SensorStale,
              "5r over 1200 ms without a new sample pair reports SensorStale");
    }
    {
        TensionAimRig total;
        total.in.target_n = 200.0;
        total.Step(10);
        TensionAimOutput out{};
        bool early_ok = true;
        bool stopped_ok = false;
        int elapsed_samples = 0;
        for (int i = 0; i < 200; ++i) {
            out = total.Sample(100.0, 100.0, 150);
            if (out.event == TensionAimEvent::Stopped) {
                stopped_ok = out.stop_hold && out.state == TensionAimState::Hold &&
                    !out.track_target;
                elapsed_samples = i + 1;
                break;
            }
            early_ok = early_ok && out.track_target && !out.stop_hold &&
                out.state == TensionAimState::Track;
        }
        Check(early_ok, "5r large error tracks continuously before the total timeout");
        Check(stopped_ok && elapsed_samples == 167,
              "5r 25 s total timeout reports Stopped in Hold");
    }

    // 7. 连续闭环仿真（皮筋 0.33 N/mm，量化 2.06 N/raw，150 ms 采样）。
    {
        TensionAimPlant plant;
        plant.SetInitial(0.050, 164.8, 179.5);
        bool no_early_stop = true;
        bool reached = false;
        double max_observed = 0;
        std::vector<double> speeds;
        TensionAimOutput out{};
        for (int tick = 0; tick < 4000; ++tick) {
            out = plant.Step();
            const double observed = 0.5 * (plant.in.force_left_n + plant.in.force_right_n);
            if (observed > max_observed) { max_observed = observed; }
            if (out.stop_hold && out.state == TensionAimState::Track) { no_early_stop = false; }
            if (out.track_target) { speeds.push_back(out.speed_mps); }
            if (out.event == TensionAimEvent::Reached) {
                reached = out.state == TensionAimState::Hold && out.stop_hold &&
                    !out.track_target;
                break;
            }
            if (out.event != TensionAimEvent::None) { break; }
        }
        Check(reached, "5r continuous simulation 164.8->179.5 N converges to Reached");
        Check(no_early_stop, "5r continuous simulation has no intermediate stop_hold in Track");
        Check(speeds.size() > 2 && speeds.front() > speeds.back() &&
                  speeds.back() >= kTensionTrackMinSpeed - 1e-9,
              "5r track speed decreases as the force error shrinks");
        Check(max_observed <= plant.in.target_n + plant.in.tolerance_n,
              "5r continuous simulation does not overshoot the target tolerance");
        const double final_obs = 0.5 * (plant.in.force_left_n + plant.in.force_right_n);
        Check(std::fabs(final_obs - plant.in.target_n) <= plant.in.tolerance_n,
              "5r final observed force is inside the target tolerance");
        plant.drift_n = -3.0;
        bool hold_ok = true;
        for (int i = 0; i < 100; ++i) {
            out = plant.Step();
            hold_ok = hold_ok && out.state == TensionAimState::Hold &&
                !out.track_target && !out.stop_hold && out.event == TensionAimEvent::None;
        }
        Check(hold_ok, "5r simulation Hold ignores -3 N force drift");
    }
    {
        TensionAimPlant plant;
        plant.SetInitial(0.050, 185.5, 161.4);
        TensionAimOutput out{};
        bool limit_hit = false;
        double final_pitch = 0.0;
        for (int tick = 0; tick < 3000; ++tick) {
            out = plant.Step();
            if (out.event != TensionAimEvent::None) {
                limit_hit = out.stop_hold && out.state == TensionAimState::Hold &&
                    out.event == TensionAimEvent::LimitHit && !out.track_target;
                final_pitch = plant.pitch_pos;
                break;
            }
        }
        Check(limit_hit && final_pitch >= plant.in.pitch_max - kPitchTolerance - 1e-9,
              "5r continuous simulation 15 m target stops with LimitHit near +95 mm");
    }
}

int main() {
    TestDualYaw();
    TestDelayedPrefetchRegression();
    TestPrefetchInterruption();
    TestSingleShotPrefetchCompletion();
    TestPidAndParams();
    TestGeometryAndServos();
    TestAxis();
    TestAxisHolding();
    TestSafety();
    TestMode();
    TestManualInventory();
    TestLeaveManual();
    TestManualSingleShot();
    TestDecock();
    TestBottomFinding();
    TestDbus();
    TestDbusFramer();
    TestWheelAndManualCancel();
    TestMagnetToggle();
    TestMagnetGuard();
    TestStallGuard();
    TestFaultReset();
    TestStickDeadband();
    TestArmTargetJog();
    TestArmStallTracking();
    TestArmLowSpeedFeedback();
    TestArmLowSpeedMotion();
    TestArmInwardRelease();
    TestArmPlantModel();
    TestArmMoveTo();
    TestInstalledStartupCanFetchFromLeft();
    TestAutoFetchTiming();
    TestFetchTest();
    TestLoadFromFetch();
    TestHomeAtAndRebase();
    TestAutomaticTwoShot();
    TestManualTwoShotSwitch();
    TestSequence();
    TestReleasePause();
    TestLockSettle();
    TestCrankSettle();
    TestProbeAndLatch();
    TestShotRecord();
    TestMatchPredicates();
    TestMatchOutsideMatch();
    TestMatchTakeover();
    TestMatchRequests();
    TestMatchFaults();
    TestMatchRig();
    TestMatchSafety();
    TestRefereeTracker();
    TestMatchReviewFixes();
    TestAutomaticHomeStartRegression();
    TestTensionModbus();
    TestHostProtocol();
    TestTunableParams();
    TestCancelFailCrankFreezeAndServoHold();
    TestSemiAutoFullFlow();
    TestFiveH();
    TestFiveJ();
    TestFiveK();
    TestFiveM();
    TestFiveO();
    TestFiveQ();
    TestFiveR();
    std::printf("PASS: %d checks\n", checks);
    return 0;
}

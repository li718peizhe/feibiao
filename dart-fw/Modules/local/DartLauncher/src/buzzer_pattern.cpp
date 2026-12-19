// 时间只由调用方传入的单调秒数推进，控制线程 1 kHz 调用也不会阻塞。
#include "buzzer_pattern.hpp"
#include <cmath>

namespace dart {
namespace {
double ValidFrequency(double freq_hz) {
    return std::isfinite(freq_hz) && freq_hz > 0 ? freq_hz : 1500.0;
}
double ValidDuration(double ms, double fallback) {
    return std::isfinite(ms) && ms > 0 ? ms : fallback;
}
}

BuzzerPattern::BuzzerPattern(double freq_hz, double on_ms, double off_ms)
    : freq_hz_(ValidFrequency(freq_hz)), on_ms_(ValidDuration(on_ms, 200.0)),
      off_ms_(ValidDuration(off_ms, 300.0)) {}

void BuzzerPattern::SetPattern(double freq_hz, double on_ms, double off_ms) {
    freq_hz_ = ValidFrequency(freq_hz);
    on_ms_ = ValidDuration(on_ms, 200.0);
    off_ms_ = ValidDuration(off_ms, 300.0);
    rephase_ = true;
}

void BuzzerPattern::SetActive(bool active, double now) {
    if (active == active_) { return; }
    active_ = active;
    rephase_ = false;
    if (!active_) {
        on_ = false;
        return;
    }
    // 故障出现的第一拍立刻拉高，鸣叫 on_ms 后才开始停。
    on_ = true;
    phase_start_ = std::isfinite(now) ? now : 0.0;
}

bool BuzzerPattern::Step(double now) {
    if (!active_) {
        on_ = false;
        return false;
    }
    if (!std::isfinite(now)) { return on_; }
    if (rephase_ || now < phase_start_) {
        // 音型刚调整或时刻倒退（测试或计时基准变化）时按新起点重新从鸣叫开始。
        rephase_ = false;
        phase_start_ = now;
        on_ = true;
        return true;
    }
    const double on_s = on_ms_ / 1000.0;
    const double period_s = (on_ms_ + off_ms_) / 1000.0;
    const double phase = std::fmod(now - phase_start_, period_s);
    on_ = phase < on_s;
    return on_;
}
}

// 故障蜂鸣器的非阻塞间歇鸣叫状态机：纯逻辑，不依赖 LibXR/HAL，主机可测。
#pragma once

namespace dart {
// 故障激活后立刻鸣叫 on_ms，再停 off_ms，如此循环；故障清除立刻停。
// 非法构造/设置参数各自回落到默认值（1500 Hz、响 200 ms、停 300 ms），非法时刻不改变当前输出。
class BuzzerPattern {
public:
    explicit BuzzerPattern(double freq_hz = 1500, double on_ms = 200, double off_ms = 300);
    // 运行中调整音型：下一拍重新从鸣叫开始；非法值各自回落默认。
    void SetPattern(double freq_hz, double on_ms, double off_ms);
    // active=true 开始间歇鸣叫（已激活时保持当前相位），active=false 立刻停止。
    void SetActive(bool active, double now);
    // 推进到 now（s），返回此刻蜂鸣器 PWM 应开还是关；结果与 On() 一致。
    bool Step(double now);
    bool On() const { return on_; }
    double Frequency() const { return freq_hz_; }
    float DutyCycle() const { return 0.005F; }
private:
    double freq_hz_, on_ms_, off_ms_;
    double phase_start_ = 0;
    bool active_ = false, on_ = false, rephase_ = false;
};
}

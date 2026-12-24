# 任务 5r 实施方案（B 版 / 独立 Planner）：修复 5q 拉力闭环（上膛态测力 + 连续平滑调节 + 防切组自启动）

- **日期**：2026-12-24
- **范围**：仅规划文档；不改任何代码、不编译、不烧录、不 push。
- **基线**：`dart-fw/Modules/local/DartLauncher` 分支 `snapshot/local-working-copy`（HEAD `13dbd82`，含 5q）；`tools/dart_studio/web/{index.html,style.css}`。

---

## 1. 现场问题根因定位（附源码行号）

针对 2026-12-24 晚实测暴露的三个核心现象，逐一核对源码定位如下：

### 1.1 现象一：“不能控制拉力”（退膛态最多拉到 ~33 N，永远到不了 164.8 N）
- **物理事实**：皮筋两端分别连接 `pitch` 丝杠与发射机构。
  - 在 `LatchState::Released`（退膛放开态）下，发射机构停在导轨顶端，皮筋处于松弛/微预张状态；即使 `pitch` 从 `+95 mm` 下移到 `+43.7 mm`，双端均值也仅从 `18.5 N` 升至 `~33 N`，物理上不可能达到 161~190 N。
  - 只有在 **`LatchState::Latched`（已上膛锁止）且滑块已回停靠位（`!Safety::SliderMustHold`）** 时，发射机构被锁止夹爪扣在导轨底部，皮筋才进入工作张力区（16.2 m→164.8 N、21.4 m→179.5 N、22.39 m→185.5 N 全部是上膛态实测值）。
- **代码双重封锁**：
  1. `src/hw/launcher_hw.cpp:863`：`UpdateTensionAim()` 硬编码 `state_.latch_state == LatchState::Released`，把唯一具备可测工作张力的 `Latched` 态拦死。
  2. `src/tunable_params.cpp:92`：`CanWriteParams(gate)` 规定 `gate.latch_state == LatchState::Latched` 时拒绝**全部**参数写入，且 `TunableParamStore::CommitSwap(gate)`（`tunable_params.cpp:290`）也调用 `CanWriteParams(gate)`。因此上膛后连写入 `ParamId 48`（含写 `0` 停止）都会被拒或无法提交到 `active` 缓冲。
- **安全边界核查**：
  - 手动 Aim 组**一直允许**上膛态点动 `pitch`（`launcher_hw.cpp:1287` 无 `latch_state` 限制；`README.md:70` 明确手动瞄好即可发射；`safety.hpp:28` 注明 `pitch` 不参与安全判据）。
  - 通用 PID 参数在上膛态仍应禁止修改（防止滑块/锁止/电机环路失稳），但 `ParamId 48..50` 仅控制拉力闭环，且受 `!SliderMustHold && !Busy && Mode::Manual && ManualGroup::Aim` 约束，对 `48..50` 做白名单特例放行**不触碰任何既有安全红线**。

### 1.2 现象二：“不是连续调，是顿挫的调”
- **状态机强启停周期**：`src/tension_aim.cpp:57-129` 沿用视觉步进范式，每移动 ≤15 mm（1.5 s）就强制完全刹停 → 等 `pitch_settled` 连续 `100 ms` → 盲等 `300 ms` → 等 4 帧 RS485（9600 bps 下约 `400~800 ms`）→ 再启动下一步。每 15 mm 停顿约 1 s，肉眼与听觉均表现为明显顿挫。
- **`MotorAxis::RampTo` 不可在运动中连续重设目标**：`src/motor_axis.cpp:27-39` 中 `RampTo()` 每次调用会把 `target_ = Clamp(Position(), ...)` 重置为当前实际位置，若运动中高频调用会因跟踪滞后引发周期性回扯；而 `MotorAxis::Jog()` 会与 `Manual()` 每 10 ms 调用的 `pitch_.Axis().Jog(0)`（`launcher_hw.cpp:1287`）冲突（`motor_axis.cpp:77-79` 遇 `jogging_ && velocity == 0` 立即 `HoldPosition()` 清积分）。

### 1.3 现象三：“滑块组下发后切到 Aim 组自动往下走 / UI 门控误导”
- **UI 门控缺项**：`tools/dart_studio/web/index.html:1450-1463` 的 `computeTensionGate(d)` 未校验左拨杆是否在 Aim 组（`rc_switches` 高 2 位未检）及 `pitch` 摇杆是否回中（`rc_right_y` 未检），也未校验 `match_override`/`estop`（`safety_flags` bit1/bit2），导致在 Slider 组时 UI 门控仍全绿、允许点「应用目标」。
- **固件无“单次武装”机制**：`TunableParamStore::SetParam` 不校验组别，Slider 组写入 `ParamId 48 = 164.8` 成功后滞留在 `active_params_.tension_target_n` 中；随后用户把左拨杆从中拨到上（进入 Aim 组），`UpdateTensionAim()` 的 `allow` 瞬间变真，直接用残留的 48 自动启动闭环。

---

## 2. 总体修改思路（B 版核心设计）

1. **物理状态对齐（上膛锁止态闭环 + 细粒度写参白名单）**：
   - 闭环运行门控由 `LatchState::Released` 改为 **`LatchState::Latched`**（且 `!Safety::SliderMustHold(state_)`，即发射机构已锁止、滑块已回顶停靠）。
   - 保持通用 `CanWriteParams(gate)` 不变（所有 PID / 视觉参数在 `Latched` 态继续禁止写入，保证既有安全与测试零回退）；新增 `ParamId 48..50` 专用写参判定，允许在 `Latched` 安全空闲态写入与提交（`CommitSwap` 同步支持 `tension_only` 双缓冲切换）。
   - 对 `ParamId 48` 的非零写入，在固件写参侧即要求 `Manual + Aim + Latched`；写 `48 = 0`（停止）在任意安全无故障空闲态均放行。
2. **彻底根治“切组自启动”（单次武装 / Arm-Once 语义）**：
   - `TunableParamStore` 维护单调递增的 `tension_target_seq_`（仅在写入 `ParamId 48` 时递增）。
   - 固件 `LauncherHardware` 维护 `bool tension_armed_ = false`：
     - 仅当 `allow` 已满足且收到新的 `tension_target_seq_`（且 `tension_target_n > 0`）时，置 `tension_armed_ = true` 启动本轮闭环；
     - 任何时候 `allow` 变假（切组、推摇杆、切无力/自动、退膛、进流程、故障）或写 `48 = 0`，立即 `HoldPosition()` + `tension_aim_.Reset()` + **`tension_armed_ = false`**；
     - 切回 Aim 组时不会因残留的 `ParamId 48` 自动动作，必须由用户在门控全绿状态下再次点击「应用目标」。
3. **连续平滑调节（`TrackRamp` + 连续追踪/终点短确认双阶段）**：
   - 在 `MotorAxis` 新增 6 行非破坏性接口 `TrackRamp(double target, double rate)`：处于斜坡运行态时只更新 `end_` 与 `rate_`、**不重置 `target_`**，让 1 kHz `MotorAxis::Update`（`motor_axis.cpp:431`）每 1 ms 连续推进斜坡，零顿挫、零回扯、与 `Manual()` 的 `Jog(0)` 零冲突。
   - `TensionAim` 改为 `Disabled → Track → Confirm → Hold`：
     - **`Track`（连续追踪）**：边走边采双站 RS485，每到一对新样本即做轻量 EMA 滤波，按误差比例调节斜坡速度（大误差满速 `10 mm/s` 连续推进，近目标线性减速至 `1.5 mm/s` 爬行）并前瞻刷新 `end_`，全程一气呵成无停顿；进入 `|err| <= tolerance_n` 时平滑刹停进入 `Confirm`。
     - **`Confirm`（终点短确认）**：停稳 `100 ms` + 短延时 `200 ms` + 采 `3` 帧确认静止拉力；到位即 `Hold/Reached`，若有残余滞后则最多柔和补微调 2 次，否则 `Hold/Stopped`。
     - **`Hold`**：完全静止，**不自动追皮筋蠕变**。
4. **UI 门控与遥测完全对齐（零协议/零后端改动）**：
   - 利用现有 `TelemetryFast` 的 `rc_switches`（`((rc_switches >> 2) & 3) === 2` 判 Aim 组）、`rc_right_y`（`Math.abs(rc_right_y) <= 0.05` 判摇杆回中）、`latch_state === 1`（判已上膛）、`safety_flags` bit1/bit2（判无比赛接管/无急停），使前端门控与固件 1:1 一致。

---

## 3. 详细技术设计

### 3.1 `src/motor_axis.{hpp,cpp}`：新增非破坏性连续斜坡接口

- 现有 `RampTo(target, rate)` 语义完全不动（兼容 `VisionAim` 与全部主机测试）。
- 新增：
  ```cpp
  // 连续更新斜坡终点与限速：已在斜坡中时不重置 target_，避免周期性回扯顿挫；否则等同 RampTo。
  bool TrackRamp(double target, double rate);
  ```
- 实现逻辑：
  ```cpp
  bool MotorAxis::TrackRamp(double target, double rate) {
      if (!Homed() || !std::isfinite(target) || !std::isfinite(rate) || rate <= 0) {
          return false;
      }
      if (active_ && !jogging_ && rate_ > 0) {
          end_ = Clamp(target, Minimum(), Maximum());
          rate_ = rate;
          return true;
      }
      return RampTo(target, rate);
  }
  ```
- 安全性：仍受 `Homed()`、有限值校验、`Minimum()/Maximum()` 软限位夹紧与 `rate` 限速约束；且 `jogging_ == false`，`Manual()` 每 10 ms 调用 `Jog(0)` 时直接 `return true` 不干扰。

### 3.2 `src/tunable_params.{hpp,cpp}`：白名单上膛态写参 + `tension_target_seq_`

1. **`ParamWriteGate` 扩展（末尾追加默认字段，兼容现有构造）**：
   ```cpp
   ManualGroup group = ManualGroup::Aim;
   ```
   `LauncherHardware::BuildParamGate()` 中填充 `gate.group = command_.group;`。
2. **写参门控规则**：
   - `CanWriteParams(gate)` 保持原样不变（普通参数 1..46 在 `Latched` 时仍返回 `false`）。
   - 新增内部辅助判定（纯逻辑，无副作用）：
     - `IsTensionParam(ParamId id)`：`id == TensionTargetN || id == TensionAimToleranceN || id == TensionPitchGain`。
     - `BaseWriteAllowed(gate)`：`!match_override && !estop && !busy && !homing && !cocking && !decocking && !slider_must_hold && fault == SafetyFault::None && (mode == Mode::Powerless || mode == Mode::Manual)`。
     - `CanWriteTensionParam(gate, id, value)`：
       - 首先必须满足 `BaseWriteAllowed(gate)`；
       - 若 `id == ParamId::TensionTargetN && value > 0.0f`：额外要求 `gate.mode == Mode::Manual && gate.group == ManualGroup::Aim && gate.latch_state == LatchState::Latched`（防止非 Aim 组或未上膛时写入非零目标）；
       - 若 `id == ParamId::TensionTargetN && value <= 0.0f`（停止命令）或 `id == 49/50`：满足 `BaseWriteAllowed(gate)` 即可（允许 `Latched` 与 `Released`/`Unknown`）。
3. **双缓冲提交与触发序号**：
   - `TunableParamStore` 新增私有成员：
     - `bool pending_tension_only_ = false;`
     - `std::uint32_t staging_tension_seq_ = 0;`
     - `std::uint32_t active_tension_seq_ = 0;`
   - `SetParam()`：
     - 普通参数走 `CanWriteParams(gate)`，成功时置 `pending_tension_only_ = false`；
     - 拉力参数 48..50 走 `CanWriteTensionParam(gate, desc->id, target)`，若当前 `!pending_swap_` 则置 `pending_tension_only_ = true`；若写入的是 `ParamId::TensionTargetN`，递增 `staging_tension_seq_`。
   - `CommitSwap(gate)`：
     - 门控条件为 `pending_tension_only_ ? BaseWriteAllowed(gate) : CanWriteParams(gate)`；
     - 切换成功时同步 `active_tension_seq_ = staging_tension_seq_; pending_tension_only_ = false;`。
   - `HostPort::CommitParams()` 透出 `std::uint32_t &tension_seq_out`（或通过 `active_params_` 旁路查询 `params_.ActiveTensionSeq()`）。

### 3.3 `src/dart_params.hpp`：5r 连续调节常量

保留 `kTensionLeftZeroRaw = 5.0`、`kTensionRightZeroRaw = 4.0`、`kTensionNPerRaw = 2.06`、`kTensionPitchSpeed = 0.010`（上限仍为 10 mm/s）、`kTensionAimFreshMs = 500`、`kTensionAimTotalTimeoutMs = 25000`，调整/新增连续调节常量：

| 常量 | 推荐值 | 说明 |
|---|---|---|
| `kTensionTrackLeadM` | `0.025 m` (25 mm) | `Track` 阶段单次前瞻限幅，远大于单采样周期位移（~2 mm），保证运动不中途刹停 |
| `kTensionTrackSpeedPerN` | `0.00125 m/(s·N)` | 误差→斜坡速度比例：误差 ≥ 8 N 满速 `10 mm/s`，4 N 为 `5 mm/s`，2 N 为 `2.5 mm/s` |
| `kTensionTrackMinSpeed` | `0.0015 m/s` (1.5 mm/s) | 近目标最低爬行速，降低滤波滞后导致的过冲 |
| `kTensionTrackEmaAlpha` | `0.5` | `Track` 阶段双端均值 EMA 系数，滤除 `1.03 N` 量化跳变 |
| `kTensionAimStableMs` | `100 ms` | `Confirm` 阶段停稳保持时间 |
| `kTensionConfirmDelayMs` | `200 ms` | `Confirm` 阶段停稳后等滤波稳定延时 |
| `kTensionConfirmFrames` | `3` 帧 | `Confirm` 阶段静止确认样本对数 |
| `kTensionSampleTimeoutMs` | `1200 ms` | 双站新样本最长等待超时（`Track` 与 `Confirm` 共用） |
| `kTensionMaxRefines` | `2` 次 | `Confirm` 发现残差超容差后最多允许柔和补调次数 |

在线调参白名单保持 `ParamId 48..50` 不变（`SchemaHash` 不变或仅保持兼容，不新增 ParamId）：
- `48 kTensionTargetN`（`0..230 N`，默认 `0`）
- `49 kTensionAimToleranceN`（`0.5..10 N`，默认 `1.5`）
- `50 kTensionPitchGain`（`0..0.010 m/N`，默认 `0.0025`）

### 3.4 `src/tension_aim.{hpp,cpp}`：连续调节状态机（纯逻辑，零硬件依赖）

- **状态枚举**：`enum class TensionAimState : std::uint8_t { Disabled, Track, Confirm, Hold };`
- **边沿事件**：沿用 `enum class TensionAimEvent : std::uint8_t { None, Reached, LimitHit, SensorStale, Stopped };`
- **输入结构体补充**：在现有 `TensionAimInput` 基础上新增 `double pitch_pos = 0;`（当前实际位置 `pitch_.Axis().Position()`，用于计算前瞻目标与软限位饱和，不依赖过时的 `pitch_target`）。
- **输出结构体扩展**：
  ```cpp
  struct TensionAimOutput {
      bool track_target = false;      // 为真时调用 pitch_.Axis().TrackRamp(target_m, speed_mps)
      bool stop_hold = false;         // 为真时调用 pitch_.Axis().HoldPosition()
      double target_m = 0;
      double speed_mps = 0;
      TensionAimState state = TensionAimState::Disabled;
      TensionAimEvent event = TensionAimEvent::None;
  };
  ```
- **状态迁移核心逻辑**：
  1. **失能检查**：`!in.allow || in.target_n <= 0.0 || in.gain_m_per_n <= 0.0` → `Reset()` 返回 `Disabled`。
  2. **首次进入**：`Disabled → Track`，记录 `run_start_ms_ = now`、`last_sample_ms_ = now`，初始化 `last_left_samples_ / last_right_samples_`、`filt_init_ = false`、`refines_ = 0`。
  3. **公共超时与测力校验**（`Track` 与 `Confirm` 均执行）：
     - 若 `!left_valid || !right_valid || left_samples == 0 || right_samples == 0 || left_age_ms > 500 || right_age_ms > 500` → 输出 `stop_hold = true`、`Event::SensorStale`，进 `Hold`；
     - 若 `now - run_start_ms_ >= 25000` → 输出 `stop_hold = true`、`Event::Stopped`，进 `Hold`。
  4. **`Track` 状态**：
     - 检测双站新样本：`left_samples != last_left_samples_ && right_samples != last_right_samples_`（首帧可用当前快照直接作为第 1 对，避免进入后白等 200 ms，但后续必须等样本递增）；
     - 若超过 `kTensionSampleTimeoutMs`（1200 ms）无新双站样本 → `stop_hold = true`、`Event::SensorStale`，进 `Hold`；
     - 收到新样本时：
       - `obs = 0.5 * (force_left_n + force_right_n)`；
       - `obs_filt_ = filt_init_ ? (alpha * obs + (1 - alpha) * obs_filt_) : obs; filt_init_ = true;`；
       - `err = in.target_n - obs_filt_`；
       - **到位判据**：若 `std::fabs(err) <= in.tolerance_n` → `stop_hold = true`，进入 `Confirm`（重置停稳计时与采样窗）；
       - **软限位饱和判据**：
         - 需减力（`err < -in.tolerance_n`，即要求 pitch 向上增大）且 `in.pitch_pos >= in.pitch_max - kPitchTolerance` → `stop_hold = true`、`Event::LimitHit`，进 `Hold`；
         - 需加力（`err > in.tolerance_n`，即要求 pitch 向下减小）且 `in.pitch_pos <= in.pitch_min + kPitchTolerance` → `stop_hold = true`、`Event::LimitHit`，进 `Hold`；
       - **连续斜坡输出**：
         - `delta = Clamp(-in.gain_m_per_n * err, -kTensionTrackLeadM, kTensionTrackLeadM)`；
         - `desired = Clamp(in.pitch_pos + delta, in.pitch_min, in.pitch_max)`；
         - `speed = Clamp(std::fabs(err) * kTensionTrackSpeedPerN, kTensionTrackMinSpeed, kTensionPitchSpeed)`；
         - 输出 `track_target = true, target_m = desired, speed_mps = speed`。
  5. **`Confirm` 状态**：
     - 等 `pitch_settled` 连续满 `100 ms`（超过 `4000 ms` 未停稳 → `stop_hold = true, Stopped` 进 `Hold`）；
     - 再等 `200 ms` 滤波稳定（若期间 `pitch_settled` 丢失则重计停稳）；
     - 收集 `3` 帧新双站样本（超时 `1200 ms` → `SensorStale` 进 `Hold`），算均值 `obs_avg` 与 `err = target_n - obs_avg`：
       - `|err| <= in.tolerance_n` → `Event::Reached`，进 `Hold`；
       - 否则若命中软限位（同上判据）→ `Event::LimitHit`，进 `Hold`；
       - 否则若 `refines_ < kTensionMaxRefines` → `++refines_`，清空 `filt_init_` 切回 `Track` 做一次柔和补调；
       - 否则 → `Event::Stopped`，进 `Hold`。
  6. **`Hold` 状态**：不输出任何运动命令，**不追皮筋蠕变**，直到 `Reset()`。

### 3.5 `src/hw/launcher_hw.{hpp,cpp}`：上膛门控 + 单次武装 + 边沿刹停

- 新增成员：`bool tension_armed_ = false; std::uint32_t applied_tension_seq_ = 0;`
- **`CommitParams` 同步点**（`launcher_hw.cpp:562-573`）：
  ```cpp
  if (host_port_.CommitParams(gate, active_params_, applied_params_version_, new_tension_seq)) {
      ...
      if (new_tension_seq != applied_tension_seq_) {
          applied_tension_seq_ = new_tension_seq;
          tension_aim_.Reset();
          tension_armed_ = active_params_.tension_target_n > 0.0;
      }
  }
  ```
  （注意：调整其他 PID 参数不再误重置 `tension_armed_`，仅新写入 `ParamId 48` 时武装或关闭。）
- **`UpdateTensionAim()` 门控**：
  ```cpp
  const bool gate_ok = kPitchInstalled && pitch_.Axis().Homed() && !Homing(pitch_.Axis()) &&
      command_.mode == Mode::Manual && command_.group == ManualGroup::Aim &&
      command_.pitch_rate == 0.0 && state_.latch_state == LatchState::Latched &&
      !sequence_.Busy() && !Safety::SliderMustHold(state_) &&
      state_.fault == SafetyFault::None && !command_.estop && !command_.match_override &&
      !command_.leave_manual && state_.remote_online &&
      active_params_.tension_target_n > 0.0 && active_params_.tension_pitch_gain > 0.0;
  if (!gate_ok) { tension_armed_ = false; }
  const bool allow = gate_ok && tension_armed_;
  ```
  - **关键效果**：在 Slider 组、未上膛、推摇杆、切无力等任何时刻，`gate_ok` 为假 → `tension_armed_` 立刻清零；切回 Aim 组时不会自启动！
  - 执行输出：
    - `if (out.track_target) { pitch_.Axis().TrackRamp(out.target_m, out.speed_mps); }`
    - `if (out.stop_hold || (prev_tension_allow_ && !allow))`：若 `pitch_.Axis().Homed() && !Homing(pitch_.Axis()) && command_.pitch_rate == 0.0`（推摇杆抢占时让 `Manual()` 接管，不覆盖摇杆），调用 `pitch_.Axis().HoldPosition()`。
    - `if (prev_tension_allow_ && !allow) { tension_aim_.Reset(); }`
  - 边沿日志保持 ≤64 B（同 5q 4 条稀疏日志）。

### 3.6 DartStudio 前端 `tools/dart_studio/web/index.html`

不改动 `protocol.py`、`server.py` 与 `TelemetryFast`（103 B）：
1. **`computeTensionGate(d)` 补齐全部 8 项**：
   - `手动模式`：`d.mode === 1`
   - `瞄准组（左拨杆上）`：`((d.rc_switches >> 2) & 3) === 2`
   - `pitch 摇杆回中`：`Math.abs(d.rc_right_y) <= 0.05`
   - `已上膛锁止`：`d.latch_state === 1`
   - `pitch 已回零`：`(d.homed_mask & 4) !== 0`
   - `无故障/无急停/非比赛占用`：`d.fault === 0 && (d.safety_flags & 6) === 0`
   - `流程空闲`：`(d.safety_flags & 32) === 0`
   - `滑块未托持`：`(d.safety_flags & 1) === 0`
2. **状态徽章与交互文案**：
   - `tensionStateBadge()` 中将“等待停稳/采样”更新为更符合连续调节的 `连续调节中` / `终点确认中` / `已到位` / `触及软限位` / `测力失效` / `未启用`。
   - 门控说明条与页面提示明确写明操作顺序（先上膛回顶 → 切手动 Aim 组回中 → 应用目标；切组后不会自启动，需重新应用）。
   - 保持「停止闭环（写 48=0）」按钮始终可点击，不被门控灰置。

---

## 4. 允许改动文件清单与严禁触碰清单

### 允许改动
1. `dart-fw/Modules/local/DartLauncher/src/motor_axis.hpp`
2. `dart-fw/Modules/local/DartLauncher/src/motor_axis.cpp`
3. `dart-fw/Modules/local/DartLauncher/src/dart_params.hpp`
4. `dart-fw/Modules/local/DartLauncher/src/tunable_params.hpp`
5. `dart-fw/Modules/local/DartLauncher/src/tunable_params.cpp`
6. `dart-fw/Modules/local/DartLauncher/src/tension_aim.hpp`
7. `dart-fw/Modules/local/DartLauncher/src/tension_aim.cpp`
8. `dart-fw/Modules/local/DartLauncher/src/hw/host_port.hpp`
9. `dart-fw/Modules/local/DartLauncher/src/hw/host_port.cpp`
10. `dart-fw/Modules/local/DartLauncher/src/hw/launcher_hw.hpp`
11. `dart-fw/Modules/local/DartLauncher/src/hw/launcher_hw.cpp`
12. `dart-fw/Modules/local/DartLauncher/test/host_test.cpp`
13. `tools/dart_studio/web/index.html`（及按需微调 `web/style.css`）

### 严禁触碰
- `src/safety.{hpp,cpp}`、`src/launch_sequence.{hpp,cpp}`、`src/match_flow.{hpp,cpp}`、`src/mode_logic.{hpp,cpp}`、`src/host_protocol.{hpp,cpp}`、`src/vision_aim.{hpp,cpp}`、`src/hw/tension_port.{hpp,cpp}`。
- `tools/dart_studio/{protocol.py,server.py,transport.py,scope.js,twin.py}`。
- `xrobot.lock`、YAML、`User/xrobot_main.hpp`（**严禁运行 `xrobot setup` / `xrobot gen`**）。

---

## 5. 实施阶段划分

- **阶段 1（纯逻辑与参数门控）**：完成 `MotorAxis::TrackRamp`、`TunableParamStore` 上膛态白名单写参 + `tension_target_seq_`、`TensionAim` 连续追踪/终点确认状态机。
- **阶段 2（适配层接入与主机单测）**：完成 `HostPort`、`LauncherHardware`（上膛门控 + 单次武装 + 边沿刹停）与 `host_test.cpp` 完整回归及新增 5r 用例；验证纯逻辑无硬件头文件依赖。
- **阶段 3（DartStudio 前端更新）**：更新 `web/index.html` 门控（Aim 组 + 摇杆回中 + `latch_state === 1` + `match_override`/`estop`）、状态徽章与文案。
- **阶段 4（固件构建与台架验收）**：强制核对并重编 `app_main.cpp.obj`（`DartLauncher` 对象尺寸可能变化，防 `.bss` 越界 `HardFault`），核对 `.bin` 大小与符号，交付用户烧录并按第 6 节台架验收。

---

## 6. 主机测试与台架验收步骤

### 6.1 主机单元测试（`test/host_test.cpp` 扩展 `TestFiveQ` / 新增 `TestFiveR`）
1. **`MotorAxis::TrackRamp` 连续性**：斜坡运行中多次更新 `end_` 和 `rate_`，验证 `Target()` 单调平滑推进、不被重置回 `Position()`、不越软限位、且 `Jog(0)` 不打断。
2. **参数写入门控隔离**：
   - `Latched + Manual + Aim` 写入 `ParamId 48 = 175.0` → `Ok` 且 `CommitSwap` 成功，`ActiveTensionSeq()` 递增；
   - `Latched + Manual + Slider` 或 `Released + Manual + Aim` 写入 `ParamId 48 = 175.0` → `ForbiddenState`；
   - `Latched` 态写入普通参数（如 `YawPosKp`、`PitchPosKp`）→ 依然 `ForbiddenState`；
   - `Latched + Powerless` / `Slider` 写入 `ParamId 48 = 0`（停止）→ `Ok` 且 `CommitSwap` 成功。
3. **连续调节闭环仿真**（含模拟皮筋刚度 `0.33 N/mm`、RS485 `2.06 N/raw` 量化与 `150 ms` 采样周期）：
   - 从 `164.8 N (89.6 mm)` 调至 `179.5 N`：验证全程连续推进（无中间 `stop_hold`）、接近目标速度递减、进入 `Confirm` 停稳后报 `Reached` 进 `Hold`，无超调振荡；
   - 进入 `Hold` 后模拟皮筋缓慢松弛 `-3 N`：验证不自动追蠕变。
4. **边界与安全用例**：
   - `15 m` 减力顶到 `+95 mm` 上软限位 → `stop_hold = true` + `LimitHit` 进 `Hold`，无故障；
   - 单站 `valid=false` 或 `age_ms > 500` 或 1200 ms 无新样本 → `stop_hold = true` + `SensorStale` 进 `Hold`；
   - 切组/推摇杆/退膛后 `allow` 下降沿 → `tension_armed_` 清零，切回 Aim 组不自启动，必须新写 `ParamId 48` 才重新启动。

### 6.2 台架验收步骤（不带镖、前方无人、人员远离发射方向）
1. **无镖上膛准备**：全轴回零（`homed_mask=31`）→ 手动滑块组拨轮下 2 s 空上膛 → 确认 `latch_state=1 (Latched)`、滑块回停靠位（`SliderMustHold=0`）、双端力进入 ~160–190 N 区。
2. **门控与防切组自启动验收**：
   - 在滑块组看 UI：「瞄准组（左拨杆上）」为红、`应用目标` 灰置；尝试从「在线调参」写 `48=170` 应返回 `FORBIDDEN_STATE`；
   - 切到手动 Aim 组（右中左上、摇杆回中）：UI 门控全绿，且 `pitch` 保持静止不动。
3. **连续平滑调节验收**：
   - 用直输拉力设为「当前均值 + 6 N」点「应用目标」：观察 `pitch` **连续平滑向下运动无顿挫**，接近目标时减速停稳，最终误差在 `±1.5 N` 内，串口打印 `拉力到位 ...`，`fault=0`；
   - 再设为「当前均值 - 6 N」：观察反向平滑向上收敛到位。
4. **中断与抢占验收**：
   - 调节中途切到滑块组 → `pitch` 立即刹停；再切回 Aim 组 → **`pitch` 保持静止不自启动**；
   - 调节中途推右手 Y 摇杆 → 摇杆立即接管 `pitch`，松手保持静止不恢复闭环；
   - 调节中途点「停止闭环（写 48=0）」→ 立即停住且返回 `OK`。
5. **15 m 软限位与退膛回滚**：
   - 距离滑条拉至 `15.0 m` 应用 → 抵达 `+95 mm` 平滑停住报 `拉力触限`，`fault=0`；
   - 完成后退膛（`Released`），确认 UI 门控变红（提示未上膛）。

---

## 7. 风险与需人工确认项

### 风险与缓解
- **上膛态调紧皮筋的机械负荷**：上膛后皮筋张力约 160–200 N，丝杠带载调紧电流高于退膛态，但仍在 `kPitchCurrentCap`（约 2000 N 额定三分之一）安全范围内；首次台架先用 ±5 N 小幅测试并观察 `pitch_cmd` 与丝杠声音。
- **RS485 滤波滞后导致的微过冲**：9600 bps 轮询 + 变送器滤波约有 150–300 ms 延迟；已通过近目标比例减速（最低 `1.5 mm/s`）与 `Confirm` 二次微调抑制，若现场仍有轻微过冲，可在线调小 `ParamId 50 kTensionPitchGain`（如 `0.0025 → 0.0018`）。
- **增量构建漏编 `app_main.cpp.obj`**：`LauncherHardware` / `TunableParamStore` / `TensionAim` 成员变动会改变 `sizeof(DartLauncher)`，构建时必须强制删除并重编 `app_main.cpp.obj`。

### 需人工确认项（最多 3 条）
1. **上膛态安全规程确认**：确认接受「在无镖/发射前 `LatchState::Latched` + 滑块已回顶停靠 + 手动 Aim 组下自动调 `pitch` 预紧力」（与目前手动 Aim 组上膛后手推摇杆调 `pitch` 的物理动作完全一致，限速 ≤10 mm/s）。
2. **仅允许 `Latched` 还是允许直输模式在 `Released` 态调试**：B 版建议固件严格限定 `Latched`（与 161~190 N 目标物理一致，避免误在松弦态把 pitch 一直拉到底）；若现场需要在松弦态测试 20–30 N 小力，需另行说明。
3. **非 Aim 组写 `ParamId 48` 直接拒绝还是允许缓存**：B 版建议固件对非 Aim 组写入非零 `ParamId 48` 直接返回 `ForbiddenState` + 单次武装防切组自启动，杜绝任何切拨杆时电机突然自启的隐患。

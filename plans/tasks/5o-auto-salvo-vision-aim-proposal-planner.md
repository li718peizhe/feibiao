# 任务 5o B 版方案（Planner 独立版）：自动模式发射前接入视觉 yaw 对中

- **日期**：2026-12-23
- **任务号**：5o
- **版本**：B 版（planner 独立调研与设计，未参考 A 版）
- **基线工作副本**：`C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher`（分支 `snapshot/local-working-copy`，HEAD `c9d8eb7`，5n 热修）
- **目标**：在自动模式（四发全自动连发、四发半自动单发、无换弹自动单发、3c 比赛自动发射）每发发射前自动启用 5m 视觉 yaw 增量闭环对中，修正发间 yaw 漂移；视觉离线/无目标/符号矛盾/未标定/放弃/超时均不阻塞发射、不产生 `SafetyFault`；手动 Aim 行为与既有安全红线不变。

---

## 一、根因与现状核对（带行号）

基于 HEAD `c9d8eb7` 源码逐行核对，自动连发发间视觉不修正由两处门控叠加导致：

1. **视觉门控在流程忙期间强制复位（`src/hw/launcher_hw.cpp:809-818`）**：
   - `LauncherHardware::UpdateVisionAim()` 的 `allow` 含 `!sequence_.Busy()`（`launcher_hw.cpp:818`）。
   - `LaunchSequence::Busy()` 定义为 `has_current_ || size_ != 0`（`src/launch_sequence.hpp:56`）。
   - 四发连发（`CommandSalvo`）或单发换弹（`CommandFireAndReload`）期间，队列从第 1 发到最后一发全程 `Busy() == true`，导致每 10 ms 拍 `allow == false`，`VisionAim::Update()`（`src/vision_aim.cpp:41-46`）持续执行 `Reset()`，状态机停在 `Disabled`，发间完全不驱动 yaw。
2. **发射“瞄准”步只判电机物理停稳，不看视觉（`src/launch_sequence.cpp:346-358, 566-568, 738-739`）**：
   - `FireSteps()` 固定展开 4 步：`发射准备`（`Action::Standby`）→ `瞄准：等 yaw / pitch 到位`（`Action::Aim`, `Condition::Aimed`, 超时 `kAimTimeout=20 s`）→ `发射：解锁`（`Action::Unlock`）→ `飞行`（`Action::Flight`）。
   - `Enter()` 对 `Action::Aim` 无操作（`launch_sequence.cpp:566-568`）；`Done()` 对 `Condition::Aimed` 仅返回 `io_.Aimed()`（`launch_sequence.cpp:738-739`）。
   - `LauncherHardware::Aimed()` 仅检查 `yaw_.Axis().Settled(kYawTolerance, kYawVelocityTolerance)` 与 `pitch_.Axis().Settled(...)`（`launcher_hw.cpp:1321-1325`）。进入 `Action::Aim` 时电机本身已停稳在旧目标上，该步当拍即过，直接进 `Action::Unlock`。
3. **10 ms 控制块调用顺序（`src/hw/launcher_hw.cpp:555-558`）**：
   - `UpdateVisionAim()`（555 行）在 `sequence_.Tick(...)`（556 行）之前执行。
   - 当 `sequence_.Tick()` 首次弹出 `Action::Aim` 时，同一拍即执行 `Enter()` 与 `Done()`（`launch_sequence.cpp:808-826`）；此时 555 行仍看到上一步的 `Aiming == false`、`vision_aim_` 刚被 `Reset()`。若不处理这 1 拍时序，视觉对中会在尚未启动的首拍就被跳过。
4. **`VisionAim` 无目标/离线/符号矛盾不会进入 `Hold`（`src/vision_aim.cpp:94-95`）**：
   - `Collect` 遇到 `!online || !has_target || dir_sign_mismatch` 时调 `EnterWaitSettle(now)` 循环重等，永远不会进入 `Hold`。因此自动发射步不能只等 `state == Hold`，必须区分“已完成/放弃”与“视觉不可用/未标定”的快退条件。
5. **既有单测约束（`test/host_test.cpp:1173, 1709-1733`）**：
   - 既有主机测试严格断言 `CommandSalvo(4)` 的 88 步中文步骤名序列（含 `"瞄准：等 yaw / pitch 到位"`）。保持 `FireSteps` 的 4 步结构与步骤名不变，可避免破坏队列容量（`std::array<Step, 64>`）与既有回归测试。

---

## 二、推荐设计

### 2.1 视觉何时允许运行（门控收敛）

仅在以下两种情况放行 `VisionAim`：
1. **流程空闲**：沿用 5m 全部规则（手动 Aim 组且 `yaw_rate == 0`，或自动模式空闲待机）。
2. **自动模式的发射“瞄准”步且在视觉等待窗口内**：`automatic && sequence_.VisionAiming()`。

`LaunchSequence::VisionAiming()` 定义为：
```cpp
bool VisionAiming() const {
    return has_current_ && current_.action == Action::Aim && elapsed_ < kVisionAutoAimTimeout;
}
```
对应 `LauncherHardware::UpdateVisionAim()` 门控改为：
```cpp
const bool auto_aiming = automatic && sequence_.VisionAiming();
const bool allow = kYawInstalled && yaw_.Axis().Homed() && !Homing(yaw_.Axis()) &&
    (manual || automatic) && state_.fault == SafetyFault::None && !command_.estop &&
    (state_.remote_online || command_.match_override) && !command_.leave_manual &&
    ((manual && command_.group == ManualGroup::Aim && command_.yaw_rate == 0.0) || automatic) &&
    (!sequence_.Busy() || auto_aiming);
```

**这样设计的三个关键收益**：
- **换弹/上膛/发射后坐期绝不乱动 yaw**：`Cock`/`Load`/`Prefetch`/`Standby`/`Unlock`/`Flight`/`Decock`/`Probe`/`FetchTest` 期间 `auto_aiming == false`，`vision_aim_` 自动 `Reset()`，避免机械振动与后坐瞬间污染视觉采样。
- **每发独立重新采样、不受 0.30° 再捕获滞环屏蔽**：上一发进入 `Unlock`/`Flight`/`Load` 后 `vision_aim_` 已 `Reset()`（清 `moves_`、`give_up_`、`aligned_` 与采样窗）；下一发进入 `Action::Aim` 时从 `WaitSettle` 重新开始，即使发间漂移仅 `0.20°`（介于 `0.15°` 容差与 `0.30°` 再捕获滞环之间），也会在 `Collect` 中主动修正，不会被 `Hold` 的 `0.30°` 滞环挡住。
- **手动模式 100% 不变**：手动模式下 `automatic == false`，`auto_aiming` 恒为 `false`，门控退化为原 `!sequence_.Busy()`。

### 2.2 每发前如何等待视觉就位与超时收口

在 `src/dart_params.hpp` 新增两项纯常量（不新增可调参数）：
- `constexpr double kVisionAutoAimTimeout = 5.0;`（s，自动 `Action::Aim` 视觉等待上限，严格小于 `kAimTimeout = 20.0 s`）
- `constexpr std::uint32_t kVisionAimUnavailableGraceMs = 300;`（ms，`online` 但 `!has_target || dir_sign_mismatch` 连续持续满该时长后视为无可用目标快退，既防 1~3 帧振动闪烁误跳过，又不在无靶场景白等 5 s）

在 `LaunchSequence::Done()`（`src/launch_sequence.cpp:738-739`）修改 `Condition::Aimed`：
```cpp
case Condition::Aimed:
    return io_.Aimed() && (elapsed_ >= kVisionAutoAimTimeout || io_.VisionAimReady());
```

**时序与收口推导**：
1. **进入 `Action::Aim` 的第 0 拍**：555 行运行时尚在 `Standby`，`auto_aiming == false`，适配器缓存 `vision_aim_ready_ = false`；556 行进入 `Action::Aim` 并调用 `Done()`，`elapsed_ == 0` 且 `VisionAimReady() == false`，本拍不跳过，停留 10 ms 等待下拍 `UpdateVisionAim()` 接管。
2. **正常运行（第 1 拍起）**：555 行看到 `auto_aiming == true`，启动 `VisionAim`：`WaitSettle`（100 ms）→ `WaitDelay`（100..400 ms）→ `Collect`（3 新帧，~100..200 ms）→ 如超容差则 `RampTo` 并回 `WaitSettle` 复核（最多 3 次）→ 进入 `Hold`。
   - 已对准时总耗时约 **0.3~0.5 s**；典型发间 0.5°~1.5° 漂移 1 次修正约 **1.2~1.8 s**；2~3 次修正约 **2.5~4.5 s**。
3. **视觉就位/放弃/不可用**：`VisionAimOutput::done` 置 `true` → `vision_aim_ready_ = true` → 只要 `io_.Aimed()` 为真（yaw/pitch 电机均停稳），`Done()` 立即返回 `true` 进入 `Action::Unlock`。
4. **视觉等待超时（`elapsed_ >= kVisionAutoAimTimeout` = 5.0 s）**：
   - `sequence_.VisionAiming()` 立刻变为 `false` → 下拍 `UpdateVisionAim()` 使 `allow = false` 并 `Reset()`，**停止继续下发任何新的 `RampTo`**。
   - `Condition::Aimed` 退化为 `io_.Aimed()`：若此时 yaw 恰好在上一拍刚下发过 `RampTo` 尚未停稳（最长 3° 步进约 2.9 s），`Action::Aim` 会继续等电机把这一段走完并 `Settled`（总耗时 ≤ ~8 s ≪ `kAimTimeout = 20 s`），随后再进入 `Action::Unlock`，**绝不会因抢跑触发 `SafetyFault::NotAimed` 或 `Timeout`**。

### 2.3 与 `Aimed()` / `Unlock` / `FireBlocker` / `SliderMustHold` / `LockOpenAllowed` 的关系

- **`LauncherHardware::Aimed()` 不改**：始终只表达物理电机停稳（`yaw` 与 `pitch` 的 `Settled`），绝不把视觉收敛并入 `Aimed()`。
- **`Action::Unlock` 与 `Safety::FireBlocker()` 不改**：`Unlock` 仍用 `Snapshot()`（其中 `state.aimed = io_.Aimed()`）检查 `FireBlocker()`。因 `Condition::Aimed` 始终以 `io_.Aimed()` 为必要条件，无论视觉成功、离线、放弃还是超时，进入 `Unlock` 时 `state.aimed` 必然为 `true`，不会产生 `NotAimed`；同时若等待视觉期间裁判闸门关闭，`FireBlocker` 仍会拦截并报 `GateClosed`，绝不向关闸门发射。
- **`SliderMustHold` / `LockOpenAllowed` / `Safety::Check` 不改**：视觉仅通过既有 `yaw_.Axis().RampTo(..., kVisionYawSpeed)` 驱动 yaw 轴，仍受 4j 实学软限位 `Clamp` 约束，不碰滑块、锁止、推杆、摆臂、磁铁与安全状态机。

### 2.4 方向死区、容差与 BIAO `direction` 口径

- **`kVisionDirDeadbandRad = 2°`**（`src/vision_frame.hpp:14`）：仅用于 `dir_sign_mismatch` 判定，保持不变。
- **`VisionAimTolerance`（`ParamId 46`，默认 `0.15°`）**：沿用现有参数与逻辑，`|avg| <= tolerance` 停止精调进入 `Hold`，`|avg| > tolerance` 即使 `direction == Center` 仍按 `yaw_rad` 精调（5m 定稿口径）。
- **自动发射前对 `direction == Center` 的处理（关键取舍）**：
  - BIAO 需 `|yaw| <= 0.002 rad (0.115°)` 持续 **1.0 s** 才输出 `direction == Center (0)`。
  - 在 `VisionAim::Update()`（`vision_aim.cpp:105-115`）中，3 帧平均 `|avg| <= tolerance (0.15°)` 后状态机即进入 `Hold` 且不再移动 yaw（仅在 `Hold` 中继续等待 `direction == Center` 把 `aligned_` 置真）。
  - **推荐口径**：自动 `Action::Aim` 以 `state == Hold` 作为视觉本轮结束（`out.done = true`），**不额外等待 BIAO 的 1.0 s `direction == Center` 计时**。理由：① 进入 `Hold` 后 yaw 本身已不再动作，多等 1 s 无精度增益且四发白耗 4 s（挤压 30 s 比赛闸门窗口）；② 当残差落在 `0.115°~0.15°` 缝隙时，BIAO 永远不会给 `direction == 0`，若硬等会每发卡满 5 s 超时；③ 进入 `Collect` 前已经过 100 ms 停稳 + 100~400 ms 延迟 + 3 个新帧平均，精度与防抖已充分保证。手动/空闲模式的 `aligned_` 与 `视觉瞄准: 到位` 日志仍严格要求 `direction == Center`，不受影响。

### 2.5 接口与状态快照设计

保持纯逻辑层零硬件依赖，仅做最小增量：

1. **`VisionAimOutput`（`src/vision_aim.hpp`）**：增加 `bool done = false;`；`VisionAim` 增加私有计时器 `std::uint32_t unavailable_ms_ = 0;`（`Reset()` 清零）。
   - 在 `VisionAim::Update(in)` 末尾（`in.allow == true` 路径）：
     - 若 `!in.vision.online || !in.vision.has_target || in.vision.dir_sign_mismatch`，累加 `unavailable_ms_ += dt`；否则 `unavailable_ms_ = 0`。
     - `out.done = (state_ == VisionAimState::Hold) || (in.gain == 0.0) || !in.vision.online || (unavailable_ms_ >= kVisionAimUnavailableGraceMs);`
   - 既有 5 状态机转移、`aligned_`、`event`、`set_target`、`target_rad` **一行不改**，确保 5m 全部单测语义 100% 保留。
2. **`LauncherIo`（`src/launcher_io.hpp`）**：新增带默认实现的虚方法：
   ```cpp
   // 自动“瞄准”步查询视觉对中是否已结束（已完成/不可用/未标定/放弃）；默认 true 保持无视觉实现不阻塞。
   virtual bool VisionAimReady() const { return true; }
   ```
   既有 `FakeIo` 无需修改即可兼容全部历史单测。
3. **`LaunchSequence`（`src/launch_sequence.hpp/.cpp`）**：
   - 新增 `bool VisionAiming() const;`
   - `Condition::Aimed` 改为 `io_.Aimed() && (elapsed_ >= kVisionAutoAimTimeout || io_.VisionAimReady())`。
4. **`LauncherHardware`（`src/hw/launcher_hw.hpp/.cpp`）**：
   - 覆写 `bool VisionAimReady() const override { return vision_aim_ready_; }`。
   - 新增私有成员 `bool vision_aim_ready_ = false;`、`bool prev_auto_aiming_ = false;`。
   - 在 `UpdateVisionAim()` 中：
     ```cpp
     const bool auto_aiming = automatic && sequence_.VisionAiming();
     const bool allow = kYawInstalled && yaw_.Axis().Homed() && !Homing(yaw_.Axis()) &&
         (manual || automatic) && state_.fault == SafetyFault::None && !command_.estop &&
         (state_.remote_online || command_.match_override) && !command_.leave_manual &&
         ((manual && command_.group == ManualGroup::Aim && command_.yaw_rate == 0.0) || automatic) &&
         (!sequence_.Busy() || auto_aiming);
     ...
     const bool prev_ready = vision_aim_ready_;
     if (prev_auto_aiming_ && !auto_aiming && !prev_ready && sequence_.Busy()) {
         XR_LOG_INFO("自动视觉超时，按当前位发射");
     }
     vision_aim_ready_ = auto_aiming && (!allow || out.done);
     prev_auto_aiming_ = auto_aiming;
     ```
   - 日志长度核对：`"自动视觉超时，按当前位发射"` = 13 个中文字符 × 3 B = **39 B**（≤ 64 B），仅超时边沿打一次，无空 `%s`。

### 2.6 具体文件与函数改动清单

| 文件 | 改动内容 |
|---|---|
| `src/dart_params.hpp` | 新增 `kVisionAutoAimTimeout = 5.0`、`kVisionAimUnavailableGraceMs = 300` |
| `src/vision_aim.hpp` | `VisionAimOutput` 增 `bool done = false`；`VisionAim` 增 `unavailable_ms_` |
| `src/vision_aim.cpp` | `Reset()` 清 `unavailable_ms_`；`Update()` 维护 `unavailable_ms_` 并计算 `out.done`（不改原状态机） |
| `src/launcher_io.hpp` | 新增 `virtual bool VisionAimReady() const { return true; }` |
| `src/launch_sequence.hpp` | 新增 `bool VisionAiming() const` |
| `src/launch_sequence.cpp` | `Done()` 的 `Condition::Aimed` 并入 `elapsed_ >= kVisionAutoAimTimeout \|\| io_.VisionAimReady()` |
| `src/hw/launcher_hw.hpp` | 覆写 `VisionAimReady()`；新增 `vision_aim_ready_`、`prev_auto_aiming_` |
| `src/hw/launcher_hw.cpp` | `UpdateVisionAim()` 放宽自动 `VisionAiming()` 门控、刷新 `vision_aim_ready_`、超时边沿短日志 |
| `test/host_test.cpp` | 新增 `TestFiveO()` 并在 `main()` 注册 |
| `README.md` | 同步自动发射前视觉对中、超时/快退策略与台架验收说明 |

---

## 三、范围与明确不改项

### 3.1 统一接入范围

所有自动发射入口均经由 `LaunchSequence::FireSteps()` 进入 `Action::Aim`，因此本方案**天然统一接入全部 4 条自动发射路径**：
1. **四发全自动连发**：`command_.salvo` → `CommandSalvo(inventory_.Remaining())`（每发前独立对中）。
2. **四发半自动单发**：`command_.fire`（`kReloadInstalled && !match_override`）→ `CommandFireAndReload()`（本发发射前对中，换弹期间复位）。
3. **无换弹自动单发**：`command_.fire`（`!kReloadInstalled`）→ `CommandFire()`。
4. **3c 比赛自动发射**：`match_override && command_.fire` → `CommandSalvo(1)`（遥控离线亦可用）。

非发射流程（`CommandCock`、`CommandLoad`、`CommandLoadFromFetch`、`CommandDecock`、`CommandProbe`、`CommandFetchTest`）不含 `Action::Aim`，全程不启用视觉。

### 3.2 明确不改项

- **安全与门控**：`src/safety.{hpp,cpp}`（`FireBlocker`、`FirePreparationBlocker`、`SliderMustHold`、`LockOpenAllowed`、`SafetyFault` 枚举）**不改**。
- **流程骨架与步骤名**：`FireSteps()` 4 步结构与中文步骤名、`ExpandOne`/`LoadSteps`/`ExpandPrefetch`/`ExpandStandby` **不改**。
- **模式与比赛逻辑**：`src/mode_logic.{hpp,cpp}`、`src/match_flow.{hpp,cpp}` **不改**。
- **电机与物理判据**：`src/motor_axis.{hpp,cpp}`、`LauncherHardware::Aimed()`、`YawConfig()` **不改**。
- **参数表与遥测**：`src/tunable_params.{hpp,cpp}`（不新增 `ParamId`，避免与 5l 的 `37..44` 冲突、不改 `SchemaHash`；写 `ParamId 45 VisionYawGain = 0` 即可在线关闭手动与自动视觉）、`src/host_protocol.{hpp,cpp}`、`src/hw/host_port.{hpp,cpp}`、`TelemetryFast`（103 B）、`TelemetryEvent`（50 B）、`TelemetryVision`（26 B）、`safety_flags` bit8/bit9、`Dart vis` 监控行格式 **均不改**。
- **上位机与工程配置**：`tools/dart_studio/**`、`tools/fake_vision.py`、`User/RobotConfig/artisans_dart.yaml`、`User/xrobot_main.hpp`、`xrobot.lock` **均不改**；严禁运行 `xrobot setup` / `xrobot gen`。

---

## 四、行为矩阵与回退策略

| 场景 | `UpdateVisionAim` 行为 | `out.done` / `VisionAimReady` | `Action::Aim` 表现 | `SafetyFault` |
|---|---|---|---|---|
| 视觉在线有目标、已对准（`\|avg\|≤0.15°`） | `WaitSettle(100ms)→WaitDelay→Collect(3帧)→Hold` | `Hold` 时 `true` | 等 ~0.3–0.5 s 后立即解锁发射 | 无 |
| 视觉在线有目标、发间 yaw 偏（如 0.5°） | `Collect→RampTo→WaitSettle→Collect→Hold`（1~3 步） | 进 `Hold` 时 `true` | 修正并复核后（~1.2–4.5 s）解锁发射 | 无 |
| `\|avg\|≤0.15°` 但 BIAO `direction≠0` | 进 `Hold` 不再动 yaw | 进 `Hold` 即 `true` | 不白等 1 s，直接解锁发射 | 无 |
| 视觉离线（`!online`，>200 ms 无帧） | `Collect` 保持不动作 | 立即 `true` | 等 10 ms（首拍后）且 `io_.Aimed()` 即发射 | 无 |
| 视觉在线但无目标（`!has_target`） | 保持当前目标不动作 | 连续 ≥300 ms 后 `true` | 1~3 帧闪烁不误跳过；持续无靶 0.3 s 后按当前位发射 | 无 |
| 视觉符号矛盾（`dir_sign_mismatch`） | 保持当前目标不动作 | 连续 ≥300 ms 后 `true` | 持续 0.3 s 后按当前位发射 | 无 |
| 未标定/在线冻结（`VisionYawGain == 0`） | 不发 `RampTo` | 立即 `true` | 等 10 ms 且 `io_.Aimed()` 即发射（不阻塞） | 无 |
| 3 次未收敛 / 顶软限位 / 8 s 未停稳（`give_up_`） | 进 `Hold` 不再发目标，打 `视觉瞄准: 停止` | `Hold` 时 `true` | 电机停稳即按当前位发射 | 无 |
| 目标抖动/间歇丢帧导致 >5.0 s 未结束 | `elapsed_≥5.0 s` 后 `VisionAiming()=false`，`Reset()` 停发新目标 | 超时分支放行，打 `自动视觉超时，按当前位发射` | 等已下发 `RampTo` 走完且 `io_.Aimed()` 后发射（≪20 s） | 无 |
| 比赛中（`match_override` + 遥控离线） | `allow=true`，正常视觉对中 | 同上 | 闸门开期间每发前对中 | 无 |
| 视觉等待期间比赛闸门关闭 | 正常等待或结束 | — | 进 `Action::Unlock` 时被 `FireBlocker` 拦截，绝不向关闸发射 | `GateClosed`（可自动恢复） |
| 视觉等待期间切无力/急停/离赛/进结算 | `allow=false`，`Reset()` | — | `Cancel()` 停流程，`StopMotors` 按 `SliderMustHold` 保持 | 无（或既有安全态） |
| 手动 Aim 组 / 自动空闲 | 与 5m 完全一致 | 不参与流程 | 流程空闲预瞄，摇杆优先挂起 | 无 |

---

## 五、测试、构建与验收标准

### 5.1 主机测试（`test/host_test.cpp` 新增 `TestFiveO()`）

1. **`VisionAim::Update` 的 `out.done` 边界**：
   - `WaitSettle`/`WaitDelay`/`Collect` 期间 `done == false`；
   - `Hold`（含 `aligned`、`\|avg\|<=tol && dir!=0`、`moves==3`、软限位 `give_up_`、8 s `unsettled`）`done == true`；
   - `gain == 0`、`!online` 立即 `done == true`；
   - `!has_target` 与 `dir_sign_mismatch`：连续 <300 ms 时 `done == false`（抗闪烁），≥300 ms 时 `done == true`，恢复有效帧清零计时。
2. **纯逻辑端到端闭环（`LaunchSequence` + `VisionAim` 驱动的测试 `Io`）**：
   - `CommandSalvo(4)`：每发进入 `Action::Aim` 后均等待视觉修正并复核至 `Hold` 再解锁；发间模拟 yaw 偏移 `0.22°`（<0.30° 再捕获滞环但 >0.15° 容差），验证因发间 `Reset()` 第 2/3/4 发均主动拉回 ≤0.15°；4 发全发完 `Shots()==4`、`Fault()==None`。
   - `CommandFire()`、`CommandFireAndReload()`、`CommandSalvo(1)`（比赛模式）：均在发射前等待视觉就位。
   - `CommandCock()`/`CommandLoad()`/`CommandDecock()`/`CommandProbe()`/`CommandFetchTest()`：全程 `VisionAiming() == false`。
3. **回退与防阻塞**：
   - 视觉离线、持续无目标（0.3 s 快退）、符号矛盾（0.3 s 快退）、`gain == 0`、3 次放弃、软限位放弃：全部完成发射且 `Fault() == SafetyFault::None`。
   - **超时 + 电机未停稳组合**：视觉在 `t = 4.9 s` 下发 `RampTo` 使 `io.Aimed() == false`，`t = 5.0 s` 后 `VisionAiming()` 变为 `false` 不再发新目标，`Action::Aim` 继续等 `io.Aimed()` 变真（如 `t = 6.5 s`）后解锁，无 `NotAimed`、无 `Timeout`。
   - **比赛闸门中途关闭**：在 `Action::Aim` 期间置 `gate_open = false`，验证 `Action::Unlock` 触发 `SafetyFault::GateClosed` 且 `unlocks == 0`。
4. **既有回归**：原 88 步连发步骤名序列、`TestFiveM()` 与全部旧用例零改动通过。

命令：
```powershell
$env:PATH = "C:\Users\Lenovo\AppData\Local\Programs\Webots\msys64\mingw64\bin;" + $env:PATH
# 模块根目录下：
$src = (Get-ChildItem src\*.cpp).FullName
g++ -std=c++17 -Wall -Wextra -Werror -O1 -Isrc test\host_test.cpp $src -o build-host\host_test.exe
.\build-host\host_test.exe
```
`hx711_port_test.exe` 复跑保持 PASS 2193。

### 5.2 纯逻辑依赖与代码规范检查

```powershell
Select-String -Path src\*.hpp, src\*.cpp -Pattern '#include\s*[<"](libxr|stm32|cmsis|FreeRTOS|main\.h)|#define'
```
- 要求零输出。
- `src/` 无动态分配（无 `new/malloc/vector/function`）、无异常/RTTI、无新宏、无防御性分支、日志 ≤64 B。

### 5.3 固件构建

- 在 `dart-fw` 下执行 `cmake --build --preset debug -j 1`：零错、模块零新警告。
- 因 `LauncherHardware` 新增成员会改变 `sizeof(DartLauncher)`，必须确认 `app_main.cpp.obj`、`launcher_hw.cpp.obj`、`launch_sequence.cpp.obj`、`vision_aim.cpp.obj` 均已重编。
- 记录 RAM/FLASH 与 `build/debug/DevC.elf` SHA-256（对照 5n：RAM `35568 B` / FLASH `258284 B`）。
- 烧录由用户按 5n 记录的 **100 kHz + `halt` + `DevC.bin`** 序列执行。

### 5.4 台架与实车验收标准（含安全注意）

**安全注意**：烧录/断电前必须先退膛、确认皮筋解除储能、滑块不托持未锁住机构、手离开机构、发射前方无人；首次验证先用**无镖空发**或**假视觉台架**，异常随时切无力（右拨杆下）。

1. **台架空发 + `fake_vision.py`（或真实 BIAO）**：
   - 自动连发/半自动单发前：人工点偏 yaw 约 1°~2° 后触发发射，观察进入 `瞄准：等 yaw / pitch 到位` 后 yaw 自动 `RampTo` 拉回并停稳再解锁，日志无 `SafetyFault`；
   - 连续 4 发模拟发间偏移（用 `fake_vision.py` 在每发飞行/装填期按 `]` 偏 0.5°~1.0°）：验证每发前均在 `Action::Aim` 自动修正并停稳再解锁；
   - 回退逐项验证：`p` 停发离线、`s` 无目标、`ParamId 45` 写 0、软限位同向大误差、`fake_vision.py --wave sweep` 模拟不收敛触发 5 s 超时（见 `自动视觉超时，按当前位发射` 后仍顺利解锁、无故障）；
   - 比赛模式 + `fake_referee.py --auto`：验证开闸后自动发射前视觉修正正常；闸门提前关闭时安全拦下 `GateClosed`。
2. **实车带镖四发连发**：
   - 全速记录 DartStudio `telemetry.jsonl`（50 Hz），确认 4 发发间若发生 yaw 偏斜，下一发 `Action::Aim` 均将 `yaw_deg` 拉回 `≤0.15°` 后再解锁；全程 `fault=0`、`homed_mask=31`；核对四发横向散布较 5n 明显收窄。

---

## 六、风险与需人工确认点

| # | 事项 | 类别 | 说明与建议 |
|---:|---|---|---|
| 1 | 自动发前是否以 `Hold`（3 帧 `\|avg\|≤0.15°`）为准，不额外等 BIAO `direction==0` 的 1.0 s 计时 | **需人工确认** | 推荐不额外等（理由见 §2.4：避免每发白耗 1 s 及 `0.115°~0.15°` 阈值缝隙卡满 5 s 超时）；若用户坚持要求必须看到 `direction==0` 才放行，需同步把 BIAO `alignment_threshold_rad` 放宽至 ≥`0.0026 rad`（0.15°）并把 `kVisionAutoAimTimeout` 适当放大 |
| 2 | 超时与无目标宽限取值：`kVisionAutoAimTimeout = 5.0 s`、`kVisionAimUnavailableGraceMs = 300 ms` | **需人工确认** | 5.0 s 覆盖 1 次 3° 大修正或 2~3 次常规发间修正，且为超时后余下 `RampTo` 留足至 `kAimTimeout=20 s` 的余量；若比赛闸门紧张可收紧到 3.5~4.0 s |
| 3 | 是否在自动单发/比赛自动发射中统一启用 | **需人工确认** | B 版推荐通过 `Action::Aim` 统一覆盖四发连发、半自动单发、无换弹单发与 3c 比赛自动发射；不需要时在线写 `ParamId 45 (VisionYawGain) = 0` 即可一键冻结 |
| 4 | 比赛闸门尾段触发 `GateClosed` 风险 | **已知权衡** | 每发前增加 ~0.3~1.8 s（最坏 5 s）视觉等待，若在闸门最后几秒触发发射可能因关闸报 `GateClosed`（安全不误发，属 `Recoverable` 故障）；这是引入视觉闭环的固有时间代价 |
| 5 | 实车后坐振动衰减时间 | **现场核对** | `Action::Aim` 在 `Load`/`Prefetch`/`Standby` 之后执行，距离上一发解锁已有数秒（第 1 发除外），且 `WaitSettle(100 ms) + WaitDelay(100..400 ms)` 会过滤电机余振；实车四发录波时核对 `Action::Aim` 进入瞬间视觉帧是否有抖动 |
| 6 | 物理零偏（`orientation_yaw`）与装填偏右不在本任务范围 | **边界说明** | 5o 解决的是发间 yaw 闭环对中，不改 BIAO `orientation_yaw` 与 5n 装填参数 `kLoadAngle`；落点系统性偏左/偏右仍通过实打标定 `orientation_yaw` 修正 |

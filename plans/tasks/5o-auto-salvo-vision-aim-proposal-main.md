# 任务 5o A 版方案（主对话）：自动模式的视觉瞄准接入（四发连射）

- **日期**：2026-12-21
- **状态**：A 版草稿（待 planner B 版对比）
- **任务号**：5o
- **需求来源**：2026-12-21 用户指令“现在做视觉接入的自动的四发连射”
- **目标工作副本**：`C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher`（分支 `snapshot/local-working-copy`，HEAD `c9d8eb7`，工作区干净；保留既有改动，不运行 `xrobot setup`/`xrobot gen`）

---

## 一、背景与现状（2026-12-21 代码核对）

1. **5m 已有视觉 yaw 闭环**：`src/vision_aim.{hpp,cpp}` 五状态机；`LauncherHardware::UpdateVisionAim()` 每 10 ms 控制拍调用，门控 `allow` 当前为：
   `kYawInstalled && yaw_.Axis().Homed() && !Homing(yaw) && (manual || automatic) && fault==None && !estop && (remote_online || match_override) && !leave_manual && ((manual && group==Aim && yaw_rate==0) || automatic) && !sequence_.Busy()`。
   输出 `set_target` 时执行一次 `yaw_.Axis().RampTo(target_rad, kVisionYawSpeed)`；视觉状态本身不产生 `SafetyFault`、不改 `Aimed()`/`FireBlocker`/遥测布局。
2. **四发连射目前没有视觉步进**：`LaunchSequence::CommandSalvo(count)` 一次性入队 N 个 `Action::One`，每个 `One` 展开为 `FireSteps`（`Standby` → `Aim`（`Condition::Aimed`）→ `Unlock` → `Flight`）以及 Load/Prefetch 等步骤；**整个连发期间 `sequence_.Busy()==true`**，`UpdateVisionAim` 的 `!sequence_.Busy()` 恒为 false，`vision_aim_` 每拍 `Reset()`。因此自动模式的四发连射、自动单发 `CommandFireAndReload()`、比赛自动发射 `CommandSalvo(1)` 在流程忙时都不会做视觉步进。
3. **现有 Aim 步只等电机到位**：`FireSteps` 的 `{"瞄准：等 yaw / pitch 到位", Action::Aim, Condition::Aimed, 0, kAimTimeout}`；`Done()` 里 `Condition::Aimed` 只返回 `io_.Aimed()`（yaw/pitch 位置与速度满足 `Settled`），不看视觉。`Unlock` 步 `Safety::FireBlocker` 检查 `state_.aimed = io_.Aimed()`，也不看视觉。
4. **2026-12-20 五发基线说明此缺口**：当时四发连发每发后必须手动切 `mode=1`（手动 Aim 组，L=U）让视觉对中，再切回 `mode=2`；`tools/dart_studio/HANDOFF.md` §4.11 明确记录“自动模式不跑视觉闭环”。电子侧本次任务就是补上自动模式每发前的视觉对准。
5. **BIAO 口径与死区**：`direction==0` 需 `|yaw|≤0.115°`（`alignment_threshold_rad=0.002`）稳定 1 s；hold 阈值 `0.0026 rad≈0.149°`。固件 `kVisionAimTolerance=0.15°`（0.002618 rad）略大于 BIAO 进入阈值，存在 `0.115°<|avg|≤0.15°` 而 `direction!=Center` 的带；现有 `VisionAim` 在此带内 `aligned_=false`、`Hold` 不动。若用 `Aligned()` 作为开火条件会卡在此带。
6. **安全红线**（必须保持）：`SliderMustHold`、`FireBlocker`、`LockOpenAllowed`、`Aimed()` 语义不弱化；视觉状态本身永不产生 `SafetyFault`；不因视觉阻塞手动/装填/退膛/回零；不改变遥测帧布局。

## 二、目标与边界

### 2.1 要做什么
- 自动模式（右拨杆上；含非比赛自动与比赛接管自动发射）的发射流程 `Aim` 步，在视觉可用时等待视觉 yaw 闭环对准完成后才进入 `Unlock` 发射；
  - 覆盖四发连射 `CommandSalvo(n)` 每一发；
  - 覆盖自动单发 `CommandFireAndReload()`；
  - 覆盖比赛自动 `CommandSalvo(1)`（`InMatch` 闸门全开触发）。
- 每发发前自动用现有 5m `VisionAim` 做 yaw 增量闭环，不再需要每发手动切 `mode=1/L=U`。
- 视觉不可用/无效/未标定/已放弃时按现有行为继续发射（best-effort），不产生 `SafetyFault`、不无限等待、不改手动 Aim 行为。

### 2.2 明确不做
- 不改 `Safety`、`FireBlocker`、`SliderMustHold`、`LockOpenAllowed`、`MatchFlow`、`ModeLogic`、`dart_params.hpp` 参数表/`ParamId`、`host_protocol.*`/遥测布局、`vision_frame.*`/协议、DartStudio、BIAO。
- 不改 `Aimed()` 语义（仍为 yaw/pitch 电机 Settled；`FireBlocker`、`state_.aimed`、比赛流程均保持）。
- 不新增 `Action`/`Condition` 枚举、不加参数、不改四发步骤顺序/库存/装填/预取/磁铁/舵机参数；视觉只影响“何时进入解锁”，不触发发射。
- 不改手动模式 Aim 点动/回零；不动 `vision_aim` 已有标定/门控口径（只加访问器供开火判据使用）。

## 三、A 版设计

### 3.1 开火前视觉就绪判据：`VisionAimReady()`
定义供自动 `Aim` 步与 `Aimed()` 做 AND 的视觉就绪信号：

- **不适用（直接 true）**：`!kYawInstalled`、`active_params_.vision_yaw_gain == 0.0`、视觉快照 `!online`、`!has_target` 或 `dir_sign_mismatch`。
- **在线且有目标（gain≠0）**：ready 当且仅当
  `vision_aim_.Aligned() || vision_aim_.WithinTolerance() || vision_aim_.GaveUp()`：
  - `Aligned()`：现有口径（`|avg|≤tolerance && direction==Center`，Hold 时持续更新）；
  - `WithinTolerance()`：最近 3 帧窗 `|avg|≤tolerance`（**不论 direction**），处理 0.115°~0.15° 带，避免死卡；
  - `GaveUp()`：现有 `give_up_`（单轮 3 步用尽 / 同向顶软限位 / 未停稳累计 >8 s）→ 放弃继续修正并放行发射，不报故障。
- **状态机尚未出结果**（WaitSettle/WaitDelay/Collect）→ 未 ready，等待；正常会被状态机内部超时/收敛终结，最坏受现有 `kAimTimeout=20 s` 步骤超时约束（非视觉直接产生的故障）。
- **缓存快照**：`LauncherHardware` 增加 `VisionSnapshot last_vision_{};`，在 `UpdateVisionAim()` 开头取得快照后保存；`VisionAimReady() const` 使用 `last_vision_`、`active_params_.vision_yaw_gain`、`vision_aim_` 状态，不在 `LaunchSequence::Done()` 二次取时间/加锁。

### 3.2 接口与流程接入
- `LauncherIo`（`src/launcher_io.hpp`）新增：
  `virtual bool VisionAimReady() const { return true; }`（默认 true，旧主机测试 stub 不被强制改；`LauncherHardware` override）。
- `LaunchSequence`（`src/launch_sequence.hpp/.cpp`）：
  - 新增公开 `bool Aiming() const { return Busy() && current_.action == Action::Aim; }`；
  - `Done()` 的 `Condition::Aimed` 改为 `return io_.Aimed() && io_.VisionAimReady();`（步骤名与 `kAimTimeout=20 s` 保持）。
- `LauncherHardware::UpdateVisionAim()`：
  - 末尾 `!sequence_.Busy()` 改为 `(!sequence_.Busy() || sequence_.Aiming())`，其余门控不变；
  - 手动模式条件仍含 `group==Aim && yaw_rate==0`，且手动无 `Action::Aim`，行为不变；
  - 自动模式在流程空闲时（原逻辑）及当前处于 `Aim` 步时允许视觉状态机运行；Load/Prefetch/Standby/Unlock/Flight 等步骤期间仍 `Reset()/Disabled`，yaw 目标保持不动。
- 执行顺序不变：每控制拍先 `UpdateVisionAim()`（刷新 `last_vision_`、推进状态机、必要时 `RampTo` yaw），再 `sequence_.Tick()`；`Done()` 用 `Aimed() && VisionAimReady()` 决定 Aim 步是否完成，完成后进入 `Unlock`（`FireBlocker` 仍只检查 `state_.aimed===Aimed()` 等原有条件）。
- `VisionAim` 新增访问器并维护标志：
  - `bool WithinTolerance() const`、`bool GaveUp() const`；
  - 新增 `bool within_tolerance_ = false;`：`Reset()` 与 `EnterWaitSettle()` 清 false；`Collect` 与 `Hold` 每完成 3 帧窗后设为 `fabs(avg) <= in.tolerance`（含 `direction!=Center` 的分支）；`give_up_` 已有。
- 不新增日志/遥测字段；现有 `视觉瞄准: 到位/停止/未标定` 边沿日志在每发 Aim 步仍会出现，可用于台架核对。

### 3.3 行为矩阵（自动 Aim 步）

| 场景 | Aim 步是否等待 | 结果 |
|---|---|---|
| 视觉在线、有目标、gain≠0、未对齐 | 等 `VisionAim` 收敛 | 收敛 `|avg|≤tol` 或 3 步/顶限/8 s 放弃后进入解锁 |
| 在线有目标、`|avg|≤tol` 但 direction!=Center（0.115°~0.15° 带） | 不等（WithinTolerance） | 容差内发射 |
| 在线有目标、gain==0 | 不等 | 原行为（电机到位后解锁） |
| 视觉离线/无目标/符号矛盾 | 不等 | 原行为 |
| 视觉在线但状态机 WaitSettle/Collect 抖动 | 等内部超时/重采 | 8 s 未停稳 give_up；Collect 600 ms 超时回 WaitSettle；最终放行 |
| 手动模式/装填/退膛/回零/手动点动 | 不走 FireSteps Aim 步/门控不变 | 无变化 |

### 3.4 改动文件清单
- `src/launcher_io.hpp`：新增 `VisionAimReady()` 虚函数默认 true；
- `src/launch_sequence.hpp`：新增 `Aiming()`；
- `src/launch_sequence.cpp`：`Condition::Aimed` 加 `&& io_.VisionAimReady()`；
- `src/vision_aim.hpp/.cpp`：新增 `WithinTolerance()/GaveUp()` 与 `within_tolerance_` 维护；
- `src/hw/launcher_hw.hpp/.cpp`：新增 `last_vision_` 缓存、`VisionAimReady()` override、`UpdateVisionAim()` allow 增加 `sequence_.Aiming()`；
- `test/host_test.cpp`：新增 5o 测试并同步既有断言；
- `README.md`：更新视觉瞄准/四发连发/自动流程说明。

**不改清单**：`safety.*`、`match_flow.*`、`mode_logic.*`、`motor_axis.*`、`pid.*`、`tunable_params.*`、`host_protocol.*`、`vision_frame.*`、`dart_inventory.*`、`slider_pair.*`、`servo_ramp.*`、`stall_guard.*`、`buzzer_pattern.*`、`tension_modbus.*`、`dart_params.hpp`、`tools/**`、`User/RobotConfig/artisans_dart.yaml`、`User/xrobot_main.hpp`、`xrobot.lock`、`plans/**`。

## 四、验证方案

### A. 主机测试与静态检查
- 按 handoff 工作流程 2：`$env:PATH = "C:\Users\Lenovo\AppData\Local\Programs\Webots\msys64\mingw64\bin;" + $env:PATH`；在模块根目录 `$src = (Get-ChildItem src\*.cpp).FullName; g++ -std=c++17 -Wall -Wextra -Werror -O1 -Isrc test\host_test.cpp $src -o build-host\host_test.exe; .\build-host\host_test.exe` 零错零警告，PASS 且新增 `TestFiveO` 执行；`hx711_port_test.exe` PASS 2193；
- 纯逻辑依赖检查 `Select-String -Path src\*.hpp, src\*.cpp -Pattern '#include\s*[<"](libxr|stm32|cmsis|FreeRTOS|main\.h)|#define'` 零输出；
- 规范：`src/` 无新增 `vector`/`function`/异常/RTTI、无新增宏、无防御性分支、`XR_LOG_*` ≤64 B、只改允许文件。

**新增测试要点**：
1. `VisionAim`：
   - `Collect` avg 在 tolerance 内但 `direction!=Center` → `WithinTolerance()==true`、`Aligned()==false`、进 `Hold`、不输出 `set_target`；
   - 1) 后 `EnterWaitSettle`/`Reset` 清 `WithinTolerance`；
   - 3 步用尽 / 同向顶软限位 / 未停稳 8 s → `GaveUp()==true`、不再输出 `set_target`；
   - `Aligned()` 现有口径不变。
2. `LaunchSequence`（FakeIo 可控制 `Aimed()` 与 `VisionAimReady()`）：
   - `CommandSalvo(4)`：`VisionAimReady()` false 时停在 Aim 步、不进入 Unlock/Flight；依次 ready=true 时四发全部完成，库存 `darts 4→0`、步骤顺序与 5n 基线一致；
   - `CommandFireAndReload()`、`CommandSalvo(1)` 同样在 Aim 步等待；
   - `VisionAimReady()` 默认 true 时既有测试全部保持通过（向后兼容）；
   - 视觉不可用（ready=true）时四发连发不被阻塞、不产生新 `SafetyFault`。
3. 既有 TestFiveM/其他测试不删断言；若有步骤数/标签断言同步核对。

### B. 固件构建
- `dart-fw` 下 `cmake --build --preset debug -j 1` 零错、模块零新警告（已知旧警告另计）；
- 注意 `LauncherHardware` 新增 `VisionSnapshot last_vision_` 会改变 `sizeof(DartLauncher)`：确认 `app_main.cpp.obj`、`launcher_hw.cpp.obj`、`launch_sequence` 相关 obj、`vision_aim.cpp.obj` 已重编；
- 记录 `build/debug/DevC.elf` SHA-256、RAM/FLASH（对比 5n：RAM `35568 B` / FLASH `258284 B`，增量合理）；
- 不跑 `xrobot setup`/`xrobot gen`，不改 YAML。

### C. 审查
- reviewer 按 5o 定稿/安全红线/规范审 diff 并独立复跑主机测试/依赖检查/构建；
- 确认：不改 `Safety`/`FireBlocker`/`SliderMustHold`/`LockOpenAllowed`/`MatchFlow`/`ModeLogic`/遥测/参数；视觉永不产生 `SafetyFault`；`Aimed()` 语义不变；无防御性代码；reviewer `APPROVED`。

### D. 台架与实车验证（烧录由用户做）
0. 烧录前安全：退膛/不带镖/滑块不托住未锁住机构/手离开发射架与摆臂夹爪/前方无人；用带 `reset halt` 的 1000 kHz OpenOCD 命令烧录（见 handoff 烧录一节），看到 `verified 258284 bytes` 等效成功。
1. **视觉可用 + 有目标**：自动模式（R=U）下准备/连发；每发 `瞄准` 步期间若目标存在偏差，`yaw_target/yaw_pos` 应按 5m 闭环步进，日志出现 `视觉瞄准: 到位 yaw=...`，随后进入 `发射：解锁`；DartStudio 记录每发 `yaw_target/yaw_pos`、`Dart vis`/`0x12`、`fault=0`。
2. **四发连射实车**：自动档左拨杆中→下 `salvo`，4 发打完 `darts 4→0`、`fault=0`、`fail_step=无`；记录发间耗时并与 12-20 基线对比（视觉等待增加的时间）。
3. **视觉不可用回退**：停 BIAO（或遮住目标/移出视野）后再自动连发/单发，Aim 步立即按原行为通过，不卡住、不新增故障、不触发视觉日志错误。
4. **回归**：手动 Aim 组 5m 收敛/离线保持/符号矛盾行为不变；自动单发 `中→上` 与比赛闸门自动发射同样在 Aim 步等视觉；`darts` 打空后重置库存手势不变。
5. 异常观察：若出现 `视觉瞄准: 停止`，确认是 3 步用尽/顶限位/未停稳，按现有 5m 复位手势（瞄准组 L 下→上拨一次）处理；若 `fault` 出现先记录 `故障/失败步` 与时间。

## 五、风险与需人工确认

1. **视觉失败仍放行发射（需确认）**：在线有目标但 3 步未收敛/顶限/8 s 未停稳 → `give_up` 后仍按现有 yaw 目标发射，不报故障、不中止流程（保持 5m“视觉不阻塞流程”原则）。备选：超时/未收敛就中止连发并报故障（更保守，但使视觉成为发射门控，影响比赛可用性）。
2. **适用范围（需确认）**：A 版把自动单发、四发连发、比赛自动发射的 `FireSteps` Aim 步统一接入视觉；若只希望四发连发接、自动单发/比赛保持原样，需要额外开关/分支，复杂度更高。
3. **BIAO direction 死区**：A 版把 `|avg|≤0.15°` 但 `direction!=Center`（0.115°~0.15° 带）视为可发射；若坚持必须 `direction==0`，该带会卡到超时或需要视觉侧把进入阈值收到 ≥0.15°，请确认。
4. **比赛自动发射时序**：`InMatch` 闸门全开触发后，Aim 步等待视觉会增加触发到解锁延迟（单发最多数步 × 约 1~2 s）；视觉无效时立即按原行为，影响可能很小；如比赛规则/闸门窗口紧需复核。
5. **BIAO 帧流抖动 / 发射瞬间断流 0.3~1.8 s**：Aim 步若恰逢 `online=false`/无目标，会立即放行而不修正；A 版不额外加“最近 N 帧稳定”门槛（会放大阻塞）；台架观察是否需要后续任务加严。
6. **无新参数/无新超时**：仍用 `kAimTimeout=20 s` 与 `VisionAim` 内部 8 s/3 步上限；若现场需要限制视觉等待总时长，后续单独立项加参数。

## 六、与 planner B 版对比时要重点核对的点
- 视觉等待放在 `Condition::Aimed` 还是新增独立的视觉步 `Action/Condition`；
- “就位”判据是否接受 `WithinTolerance`（direction 死区）以及 `give_up` 放行策略；
- `VisionAim` 在 `sequence_.Busy()` 期间允许运行的条件是否只限 `Aiming()`，是否会影响手动/装填/退膛；
- `last_vision_` 缓存 vs 在 `LaunchSequence::Done()` 中取快照的实现取舍；
- 是否需要在 `Unlock` 的 `FireBlocker` 或遥测中体现视觉就绪（A 版：不改安全）；比赛/单发/四发是否统一接入。

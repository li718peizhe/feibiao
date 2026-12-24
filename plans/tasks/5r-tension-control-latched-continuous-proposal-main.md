# 任务 5r：修复 5q 拉力闭环（上膛态测力 + 连续平滑调节 + UI 门控补全）——A 版方案（主对话）

状态：A 版初稿（待 planner 独立出 B 版后合稿）

## 一、背景与现场复现（2026-12-24 晚，任务 5q 已烧录上板）

用户需求：上位机「拉力控制」页拖距离滑条/下发拉力，pitch（3508 丝杠）自动把皮筋拉力调到该距离对应的目标拉力。

5q 实施后现场实测（小电脑 logger `records/20261224_5q_tension/telemetry.jsonl`）：
- 回零并退膛后：`latch_state=2 (Released)`、`homed_mask=31`、`fault=0`、手动 Aim 组（左拨杆上）；`pitch=95.0 mm`（+95 mm 上软限位）时双端均值 **18.5 N**。
- 写 `ParamId 48 = 164.8 N`（16.2 m）后在 Aim 组闭环运行：pitch 从 95 mm 逐段降到约 43.7 mm，双端均值只从 18.5 N 升到约 33 N；始终达不到 164.8 N，最后到限位/被用户切 Powerless 停住（`latch=2` 全程）。
- 运动是**顿挫**的：每步 15 mm（10 mm/s 约 1.5 s），之后停稳 100 ms + 延时 300 ms + 收 4 帧新样本（约 0.5~1.4 s）再走下一步，肉眼是一段一段走。
- 用户点「应用目标」时左拨杆在**中（滑块组）**，固件门控要求手动 Aim 组（左拨杆上），所以当时不动；但 `ParamId 48=164.8` 已写入固件并保留，之后把左拨杆切到上（Aim 组）门控一满足，3508 就自动往下调了一段（未再点应用）。UI 门控 7 项拿不到组别/摇杆状态，仍显示全绿，误导用户。

## 二、根因

1. **测力状态用错**：映射表 3 个点的拉力（164.8 N @ pitch 89.6 mm、179.5 N @ 50.5 mm、185.5 N @ 27.7 mm）都是**上膛（Latched）发射前**测得的皮筋发射预紧力；5q 采纳 A 版保守门控，只允许 `latch==Released`（退膛松弦）时动 pitch。退膛态皮筋是松的，实测只有 15~35 N，无论怎么调 pitch 都到不了 161~190 N 的目标，闭环只会一路往下顶到软限位。这是 5q 方案的硬伤。
2. **控制律是分段步进**：`WaitSettle(100 ms)→WaitDelay(300 ms)→Collect(4 帧)→RampTo 15 mm→循环`，本来就设计成顿挫的，不是连续跟随。
3. **UI 门控缺项**：`computeTensionGate()` 没有检查「手动 Aim 组」和「摇杆回中」；遥测里其实有 `mode`、`rc_switches`（右拨杆位低 2 位、左拨杆位高 2 位：0=下/1=中/2=上）、`rc_left_x`、`rc_right_y`，可以推导出来，不需要改遥测布局。
4. **参数写入与闭锁**：`CanWriteParams()` 在 `latch==Latched` 时拒绝所有参数写入，所以放开上膛态闭环后必须同时让 `48/49/50` 在上膛手动空闲时仍可写（其它参数仍拒绝）。

## 三、A 版修改方案

### 3.1 固件门控（`src/hw/launcher_hw.cpp` `UpdateTensionAim()`）
- `allow` 的锁止条件从 `latch_state == Released` 改为 **`latch_state == Latched`**（只允许上膛态闭环；`Released` 与 `Unknown` 均不动）。
  - 理由：目标力映射（161~190 N）只在皮筋被上膛拉紧时存在；退膛态只能测到 15~35 N，允许它动只会重现今晚的“追不到目标一路顶限位”。
  - 手动 pitch 点动本来就不受锁止状态限制（`Manual()` 只查回零），上膛态自动小步调 pitch 不新增机构风险；仍保留：手动 Aim 组、`pitch_rate==0`、pitch 已回零不在回零、流程空闲、`!SliderMustHold`、无故障/急停、非比赛接管、非 leave_manual、遥控在线、target>0、gain>0。
- 保留门控下降沿 `HoldPosition()` + `Reset()` 与参数版本变化 `Reset()`（切组、退膛、切自动、上膛状态变化、停止写 0 都会立即刹停残留 RampTo）。

### 3.2 参数写入门控（`src/tunable_params.cpp` 等）
- `CanWriteParams()` 保持原规则不变（上膛态拒绝所有参数写入）。
- 在 `TunableParamStore::SetParam()` 中增加**仅对 48/49/50 的例外**：当 `gate.latch_state==Latched` 时，若 `match_override/estop/busy/homing/cocking/decocking/slider_must_hold` 均为假、`fault==None`、`mode==Manual`（或 Powerless 维持原规则），仍允许写 `kTensionTargetN / kTensionAimToleranceN / kTensionPitchGain`；其它 ParamId 一律 `ForbiddenState`；`ResetAll` 仍按原规则拒绝。
- 不允许改成全局放宽，避免上膛时误改电机增益/安全相关参数。

### 3.3 连续平滑控制律（`src/tension_aim.hpp/.cpp`）
去掉 `WaitSettle→WaitDelay→Collect` 的“停稳—等待—采 4 帧—15 mm 步进”循环，改成**连续比例位置跟随**：
- 状态：`Disabled → WaitReady → Track → Hold`（事件枚举沿用 `Reached / LimitHit / SensorStale / Stopped`，日志文案与 ≤64 B 不变）。
  - `WaitReady`：pitch 停稳连续 100 ms 后进入 `Track`（避免切组/刚上膛瞬态）。
  - `Track`：每拍/每次双站都有新样本对时读双端均值 `obs=0.5*(F_L+F_R)`（要求两站 `valid && samples>0 && age<=500 ms`，否则 `SensorStale→Hold`；超过 500 ms 没有新的双站样本对也判 `SensorStale`）。
    - 误差 `err = target_n - obs`；若 `|err| <= tolerance_n`：不再向前追，若 pitch 停稳（并连续保持约 200 ms）→ `Reached → Hold`；期间不对新目标累积（Hold 后不追蠕变）。
    - 否则 `desired = Clamp(pitch_pos - gain_m_per_n * err, pitch_min, pitch_max)`；再限制目标不超前实际位置超过 `kTrackMaxLead=0.015 m`（防积分/前馈跑飞）；`RampTo(desired, kTensionPitchSpeed=0.010 m/s)`。每收到新力样本对就按**当前 pitch_pos**重算 desired，而不是在旧目标上累加；误差大时 desired 稳定领先实际位置约 15 mm，pitch 以 10 mm/s 连续走；误差变小时领先量自动缩小并平滑收口，无固定停顿。
    - 软限位：`desired` 被夹到限位且 `pitch_pos` 到限位、`|err|>tolerance_n` 时发 `LimitHit → Hold`（不报故障）。
    - 超时：开始后超过 25 s 仍未 `Reached` → `Stopped → Hold`；保留 `kTrackMaxLead` 防 s 级狂追。
- 取消原 14 步/单步 15 mm 计数；参数默认 `gain=0.0025 m/N`、`tolerance=1.5 N` 暂保持不变（今晚台架可在线调 49/50 找合适阻尼）。
- 不新增宏/异常/vector/function，日志 ≤64 B；遥测帧布局不改。

### 3.4 DartStudio 门控与提示（`web/index.html`、`web/style.css`）
- `computeTensionGate(d)` 改为：
  - 手动模式（`mode===1`）
  - 无故障（`fault===0`）
  - **已上膛且锁止已确认（`latch_state===1`）**（替代「已退膛且已放开」；`Released/Unknown` 都会显示不满足）
  - pitch 已回零（`homed_mask & 4`）
  - 流程空闲（`safety_flags & 32 == 0`）
  - 滑块未托持（`safety_flags & 1 == 0`）
  - 遥控在线（`fault!==1`）
  - **手动 Aim 组（左拨杆上）**：`((d.rc_switches >> 2) & 3) === 2 && (d.rc_switches & 3) === 1`（右拨杆中=手动、左拨杆上=Aim）
  - **摇杆回中**：`Math.abs(d.rc_left_x)<=0.05 && Math.abs(d.rc_right_y)<=0.05`
- 常驻提示改为：「拉力闭环只在手动 Aim 组（左拨杆上）+ 摇杆回中 + 已上膛（锁止已锁住）时动作；退膛/锁止未知时 pitch 不动；切组、上膛/退膛状态变化或「停止闭环」会立即刹停。先上膛，再应用目标。」
- 其余映射表、距离/直输模式、采数、状态徽章（含触限/测力失效）保留；`已退膛且已放开` 判断文案同步改。
- 可选：`applyTensionTarget()` 用本地门控复查一次，不满足时只 log 警告不下发（避免把 48 留在固件里、切组后突然动）。**A 版倾向加上**：门控不满足时不下发并提示，防止再次出现“不在 Aim 组写进去、切组后自己动”。

### 3.5 文档与交接
- `README.md` 拉力控制、门控、台架步骤同步；`handoff.md` 主对话维护。

## 四、改动文件

**修改**
- `dart-fw/Modules/local/DartLauncher/src/tension_aim.hpp`、`src/tension_aim.cpp`
- `src/hw/launcher_hw.cpp`（`UpdateTensionAim` 门控锁止条件）
- `src/tunable_params.hpp` / `.cpp`（48/49/50 上膛态写入例外；必要的测试辅助接口）
- `src/dart_params.hpp`（如新增 `kTrackMaxLead` 等常量）
- `test/host_test.cpp`（`TestFiveQ` 改写 + 新增用例）
- `README.md`
- `tools/dart_studio/web/index.html`、`web/style.css`
- `handoff.md`（主对话）

**不改**：`host_protocol.*` 遥测布局、`safety.*`、`launch_sequence.*`、`match_flow.*`、`mode_logic.*`、`motor_axis.*`、`vision_*`、`tension_modbus.*`、`hw/tension_port.*`、`artisans_dart.yaml`、`xrobot.lock`、`server.py/protocol.py/transport.py/scope.js/twin.py`。

## 五、阶段划分

1. 阶段 1（固件+主机测试）：改 `tension_aim.*`、`launcher_hw.cpp`、`tunable_params.*`、`dart_params.hpp`、`test/host_test.cpp`；跑 host_test / hx711 / 依赖检查。
2. 阶段 2（固件构建）：`cmake --build --preset debug -j 1` 零错零模块 warning，核对 obj 重编与 ELF/BIN 哈希。
3. 阶段 3（DartStudio）：改 `web/index.html`、`web/style.css`；`node --check`、`unittest test_protocol test_sessions` 13 OK。
4. 阶段 4（审查+推送）：reviewer 复核；通过后推 `li718peizhe/feibiao` main 并同步小电脑（保留本地 6 修改文件与 telemetry），Chrome 刷新；本机源同步。
5. 阶段 5（用户台架）：烧 5r BIN → 回零 → 上膛（探测/上膛到 `latch=1`，无镖、手离开、前方无人）→ 手动 Aim 组 → 点停止/确认 48=0 → 直输目标 = 上膛当前均值 ±4 N 验证方向连续平滑与收敛 → 再试距离映射 16.2/18/20 m → 记录日志与 48/49/50。

## 六、验证与验收

- 主机测试（`host_test`）新增/更新覆盖：
  1. 门控：`latch==Latched` 允许；`Released`/`Unknown` 不允许；Aim 组/摇杆回中/无故障/空闲/未托持等原门控保持。
  2. 参数写入：`Latched`+Manual+空闲无故障时 `48/49/50` 写入成功；同条件下其它参数（如 45/46/40）仍返回 `ForbiddenState`；Busy/故障/持滑块/fault 仍拒绝；`ResetAll` 仍拒绝。
  3. 连续控制：进入 Track 后每新样本对更新目标、不受旧 15 mm 步进停顿限制；`|err|<=tol` 且停稳后 `Reached→Hold`，之后力漂 2 N 不再动；目标 > 实测 → pitch 逐步减小、目标 < 实测 → pitch 增大；单步不超 max lead；软限位饱和 `LimitHit`；双站无效/过旧/无新样本 500 ms → `SensorStale`；25 s 超时 `Stopped`；门控下降沿调用 `HoldPosition()+Reset()`；参数版本变化 `Reset()`。
  4. 不新增宏/异常/vector/function，纯逻辑依赖检查零输出，日志 ≤64 B。
- 固件构建：`cmake --build --preset debug -j 1` 零错、模块零警告；`app_main/launcher_hw/tunable_params/tension_aim` 等 obj 重编；记录 RAM/FLASH/ELF/BIN SHA-256。
- DartStudio：`node --check` 内联脚本通过；单测 13 OK；页面门控含 9 项（含 Aim 组/摇杆回中/上膛），提示更新；小电脑 GET `/`/`/style.css` 含新文案。
- 台架（用户）：上膛后目标 = 当前均值 ±4 N 时 pitch 连续平滑移动（无一段一段停顿）、方向正确、收敛到 ±1.5 N 且停住不动；写 48=0/切组/退膛/切自动立即停；切到非 Aim 组或不在上膛态时「应用目标」灰置/提示，不下发；上膛态改 48/49/50 生效；`fault=0` 全程。

## 七、风险与需人工确认

1. **上膛态调 pitch 的机械负载**：皮筋 165~190 N 下丝杠受力，需台架先小目标（±4 N）确认 3508 不堵转/不过热、丝杠能稳；若异常立即写 48=0/切组。已在手动 Aim 组允许用手柄点动 pitch（不受锁止限制），自动化不改变机构受力形式，但属于新增自动动作，需用户确认可接受。
2. **上膛态参数写入例外**：仅 48/49/50，其它参数保持 `Latched` 拒绝；需 reviewer 逐项核对门控，确保不绕过安全限制。
3. **连续控制稳定性**：反馈有延迟与 1.03 N 量化，增益 2.5 mm/N + 10 mm/s 下需台架看是否过冲/振荡，可在线调 49/50；若需改默认增益，另记。
4. **默认行为**：`48` 保留在固件里，切组/再上膛回 Aim 组会自动恢复闭环；UI 门控不满足时不再下发（A 版倾向），减少“切组突然动”。是否在退膛/切组时自动把 48 清 0：默认**不清**（保留目标，上膛后自动调），如用户要求可改为清 0。
5. **本次不解决**：皮筋蠕变追踪（Hold 后不追）、多温度/老化曲线拟合、距离映射表重拟合（今晚采数后另做）。

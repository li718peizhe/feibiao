# 任务 5r：修复 5q 拉力闭环（上膛态测力 + 连续平滑调节 + 防切组自启动）

状态：**已规划**（A/B 合稿，待派 worker；基线模块 `13dbd82` + DartStudio `08c5170`）

## 一、背景与现场根因（2026-12-24 晚实测）

用户需求：上位机「拉力控制」页滑距离进度条或直输目标拉力，下发后自动把双端观测力均值调到目标拉力。

5q 上板实测（小电脑 logger `records/20261224_5q_tension/telemetry.jsonl`）：
- 回零退膛后 `latch_state=2 Released`、`homed_mask=31`、`fault=0`；`pitch=95.0 mm` 时双端均值 18.5 N；写 `ParamId 48=164.8 N`（16.2 m）后在手动 Aim 组运行，pitch 从 95 mm 降到 43.7 mm，均值只升到约 33 N，到不了 164.8 N，最后顶到限位/被切 Powerless 停住。
- 运动“顿挫”：5q 状态机每步 ≤15 mm（10 mm/s ≈1.5 s）后强制停稳 100 ms + 延时 300 ms + 等 4 帧新样本（约 0.4~0.8 s）再走下一步。
- 在滑块组/非 Aim 组点「应用目标」时 UI 门控全绿、`48=164.8` 已写入固件；随后左拨杆切到上（Aim 组），门控一满足就用残留 48 自动启动，3508 自己往下走。

根因：
1. **锁止状态门控与测力口径冲突**：映射表 164.8/179.5/185.5 N 都是**上膛（Latched）发射前**的皮筋预紧力；5q 只允许 `latch==Released`（退膛松弦）动 pitch，松弦态物理上只能到 15~35 N，闭环绕不过去，只会一路向软限位顶。
2. **控制律是分段步进**：`WaitSettle(100 ms)→WaitDelay(300 ms)→Collect(4 帧)→RampTo 15 mm`，本质顿挫；且 `MotorAxis::RampTo()` 每次调用会把 `target_` 重置为当前实际位置，不能在高频重算目标时保持平滑。
3. **无“单次武装”**：`ParamId 48` 不校验组别，残留目标在切回 Aim 组时自动恢复闭环；UI 门控缺 Aim 组/摇杆回中/急停/比赛占用检查（用现有 `rc_switches`、`rc_right_y`、`safety_flags` 可补齐，零协议改动）。
4. **上膛态写参被全锁**：`CanWriteParams()` 在 `Latched` 时拒绝所有参数写入且 `CommitSwap` 也受它限制，放开上膛态闭环后必须对 `48..50` 做写参白名单。

## 二、方案对比与采纳

| # | 分歧点 | A 版（主对话） | B 版（planner） | 采纳与理由 |
|---|---|---|---|---|
| 1 | 连续控制怎么实现 | 每个新样本用 `RampTo(pitch_pos + delta, 10 mm/s)` 连续重算目标，不加新接口 | 新增 `MotorAxis::TrackRamp(target, rate)`：斜坡运行中只改 `end_/rate_` 不重置 `target_`；`TensionAim` 改 `Track→Confirm→Hold`，误差比例调速（10→1.5 mm/s）+ EMA + 终点短确认（消隐滞后/最多 2 次柔和补调） | **采纳 B**。代码事实：`motor_axis.cpp:31` `RampTo()` 每次把 `target_=Position()`，A 的高频调用会回扯；B 的 Track/Confirm 对 RS485 150~300 ms 滤波滞后更稳，且不碰 `Manual()` 的 `Jog(0)`。A 的“按实际位置重算不累积”思想由 B 的 `desired=pitch_pos+Clamp(-gain*err,±lead)` 吸收 |
| 2 | 切组/切回是否自动恢复 | 仅靠 UI 门控不满足时不下发；固件保留 48，切回 Aim 自动恢复 | 固件 `tension_target_seq_` + `tension_armed_` 单次武装：门控失效立即 `HoldPosition()+Reset()` 并清武装，切回 Aim 必须有新写 48 才启动 | **采纳 B**。从固件根治“切回组自己动”，也是用户明确抱怨的现象；A 的“UI 门控不满足不下发 + 提示”作为补充保留 |
| 3 | 上膛态参数写入白名单 | `48/49/50` 在 `Latched` + 基础空闲态放行 | 更细：普通 `CanWriteParams` 不变；48..50 走 `CanWriteTensionParam`：非零 `48` 必须 `Manual+Aim+Latched`；`48=0` 停止与 `49/50` 只需基础空闲门控；`CommitSwap` 支持 `tension_only` 并带序号 | **采纳 B**。非 Aim/未上膛写非零 48 直接 `ForbiddenState`，从写入口也堵住切组自启；停止命令始终放行更安全 |
| 4 | UI 门控项 | 9 项：手动/无故障/已退膛/回零/空闲/未托持/遥控在线 + 左拨杆 Aim 组 + 左右摇杆回中 | 8 项：手动模式 / 瞄准组(左拨杆上) / pitch 摇杆回中(`|rc_right_y|<=0.05`) / 已上膛锁止(`latch_state===1`) / pitch 回零 / 无故障·无急停·非比赛占用(`fault===0 && (safety_flags&6)===0`) / 流程空闲(`safety_flags&32===0`) / 滑块未托持(`safety_flags&1===0`) | **采纳 B**。门控与固件 1:1（固件只查 `pitch_rate==0`，取决于右摇杆纵向；`mode===1` 已含右拨杆中；遥控离线会置 fault=1，被无故障项覆盖）；A 的 `rc_left_x` 检查固件并不拦，保留会让 UI 比固件更严且可能误灰，不采纳 |
| 5 | 控制常数与终点确认 | 无 Confirm；lead 15 mm；沿用原增益/容差；无双确认 | lead 25 mm、速度比例 `0.00125 m/(s·N)`、最低 1.5 mm/s、EMA α=0.5、停稳 100 ms + 延时 200 ms + 3 帧确认、最多 2 次补调、采样超时 1200 ms、总超时 25 s | **采纳 B**。量化 1.03 N、采样慢，Confirm+补调可避免过冲；`gain/tolerance` 默认仍 0.0025 m/N、1.5 N 可在线调 |
| 6 | 允许改的文件/文档 | 含 `README.md`、`handoff.md` | 偏代码文件，未列 README/handoff | **采纳 A**：加入 `README.md`（拉力控制/门控/台架同步）和 `handoff.md`（主对话维护，实施后更新）；代码文件按 B 清单 |
| 7 | 实施阶段 | 含审查/推送/小电脑同步 | 仅到固件构建与台架 | **合并采纳 A**：补上 reviewer 审查、推 feibiao main、小电脑同步与刷新、烧录台架；B 的“强制删除并重编 `app_main.cpp.obj` 防 `sizeof(DartLauncher)` 变大踩 bss”写入构建验收 |

一致项（A、B 相同）：闭环门控锁止条件改为 `Latched`（Released/Unknown 均不动）；不改遥测/协议布局；不改 `safety.*`/`launch_sequence.*`/`match_flow.*`/`mode_logic.*`；Hold 后不追蠕变；上膛带载先小目标验证。

## 三、定稿设计

### 3.1 `src/motor_axis.{hpp,cpp}`：新增非破坏性连续斜坡
- 现有 `RampTo` 语义不动；新增 `bool TrackRamp(double target, double rate)`：
  - 未回零/非有限/`rate<=0` 返回 false；
  - 若 `active_ && !jogging_ && rate_ > 0`：只更新 `end_ = Clamp(target, Minimum(), Maximum())`、`rate_ = rate`，**不重置 `target_`**，返回 true；
  - 否则退回 `RampTo(target, rate)`。
- 与 `Manual()` 每 10 ms 的 `Jog(0)` 不冲突（`active_` 且 `jog_==0` 时 `Jog(0)` 直接返回 true）。

### 3.2 `src/tunable_params.{hpp,cpp}` + `src/hw/host_port.*`：写参白名单与触发序号
- `ParamWriteGate` 末尾追加默认字段 `ManualGroup group = ManualGroup::Aim;`；`BuildParamGate()` 填 `g.group = command_.group`。
- `CanWriteParams(gate)` 保持原样（普通参数 `1..46` 在 `Latched` 仍拒绝）。
- 新增内部判定：
  - `IsTensionParam(id)`（48/49/50）；
  - `BaseWriteAllowed(gate)` = `!match_override && !estop && !busy && !homing && !cocking && !decocking && !slider_must_hold && fault==None && (mode==Powerless || mode==Manual)`；
  - `CanWriteTensionParam(gate,id,value)`：先要 `BaseWriteAllowed`；`id==48 && value>0` 还必须 `mode==Manual && group==Aim && latch_state==Latched`；`id==48 && value<=0`（停止）或 `id==49/50` 只要 `BaseWriteAllowed`（任何锁止状态均可）。
- `TunableParamStore` 增加 `pending_tension_only_`、`staging_tension_seq_`、`active_tension_seq_`：
  - 普通参数写入走 `CanWriteParams`，成功后 `pending_tension_only_=false`；
  - 48..50 走 `CanWriteTensionParam`，若当前无 pending swap 则标 `pending_tension_only_=true`；写 `48` 时 `++staging_tension_seq_`；
  - `CommitSwap(gate)`：`pending_tension_only_ ? BaseWriteAllowed(gate) : CanWriteParams(gate)`；成功后 `active_tension_seq_=staging_tension_seq_`、清 `pending_tension_only_`；
  - `HostPort::CommitParams()` 输出/返回新的 `tension_seq`（通过 `params_.ActiveTensionSeq()` 或引用参数，保持现有调用方简单）；`ResetAll` 仍按原 `CanWriteParams` 拒绝。

### 3.3 `src/dart_params.hpp`：连续调节常量
保留 `kTensionLeftZeroRaw=5`、`kTensionRightZeroRaw=4`、`kTensionNPerRaw=2.06`、`kTensionPitchSpeed=0.010`、`kTensionAimFreshMs=500`、`kTensionAimTotalTimeoutMs=25000`；按 B 版新增/调整：
- `kTensionTrackLeadM = 0.025`
- `kTensionTrackSpeedPerN = 0.00125`
- `kTensionTrackMinSpeed = 0.0015`
- `kTensionTrackEmaAlpha = 0.5`
- `kTensionAimStableMs = 100 ms`（Confirm 停稳）
- `kTensionConfirmDelayMs = 200 ms`
- `kTensionConfirmFrames = 3`
- `kTensionSampleTimeoutMs = 1200 ms`
- `kTensionMaxRefines = 2`

### 3.4 `src/tension_aim.{hpp,cpp}`：`Disabled→Track→Confirm→Hold`
- `TensionAimInput` 增 `double pitch_pos = 0;`；`TensionAimOutput` 改为 `track_target/target_m/speed_mps` + `stop_hold` + `state/event`。
- 失能：`!allow || target<=0 || gain<=0` → `Reset()` 回 `Disabled`。
- 首次进入：`Disabled→Track`，记 `run_start_ms_=now`、初始化样本序号/EMA/`refines_=0`。
- Track/Confirm 共用校验：任一测力站 `!valid || samples==0 || age>500` 或 1200 ms 无新双站样本 → `stop_hold=true` + `SensorStale` → `Hold`；总超时 25 s → `stop_hold=true` + `Stopped` → `Hold`。
- `Track`：新双站样本对时 `obs=0.5*(F_L+F_R)`，EMA(α=0.5) 滤波；`err=target-obs_filt`；
  - `|err|<=tolerance` → `stop_hold=true` 进 `Confirm`；
  - 需减力且 `pitch_pos >= pitch_max - kPitchTolerance`（或需加力且在 `pitch_min`）→ `stop_hold=true` + `LimitHit` → `Hold`；
  - 否则 `delta = Clamp(-gain*err, ±kTensionTrackLeadM)`；`desired=Clamp(pitch_pos+delta, min, max)`；`speed=Clamp(|err|*kTensionTrackSpeedPerN, kTensionTrackMinSpeed, kTensionPitchSpeed)`；输出 `track_target=true, target_m=desired, speed_mps=speed`。
- `Confirm`：`pitch_settled` 连续 100 ms（>4000 ms 未停稳 → `stop_hold + Stopped`）→ 再等 200 ms（期间失稳重计）→ 采 3 帧新双站样本求均值 `obs_avg`：
  - `|target-obs_avg|<=tolerance` → `Reached` → `Hold`；
  - 命中软限位 → `LimitHit` → `Hold`；
  - 否则 `refines_<2` → `++refines_`、清 EMA 回 `Track` 做柔和补调；
  - 否则 `Stopped` → `Hold`。
- `Hold`：只发 `stop_hold` 或不输出运动指令；不追蠕变，直到 `Reset()`。

### 3.5 `src/hw/launcher_hw.{hpp,cpp}`：上膛门控 + 单次武装 + 刹停
- 新增 `bool tension_armed_=false; std::uint32_t applied_tension_seq_=0;`。
- `CommitParams` 成功后若 `new_tension_seq != applied_tension_seq_`：更新 `applied_tension_seq_`、`tension_aim_.Reset()`、`tension_armed_ = active_params_.tension_target_n > 0`。（调其它 PID 参数不再误重置武装。）
- `UpdateTensionAim()`：
  ```
  gate_ok = kPitchInstalled && pitch.Homed() && !Homing(pitch) &&
            command_.mode==Manual && command_.group==Aim && command_.pitch_rate==0.0 &&
            state_.latch_state==Latched && !sequence_.Busy() && !Safety::SliderMustHold(state_) &&
            state_.fault==None && !command_.estop && !command_.match_override &&
            !command_.leave_manual && state_.remote_online &&
            active_params_.tension_target_n > 0 && active_params_.tension_pitch_gain > 0;
  if (!gate_ok) tension_armed_ = false;
  allow = gate_ok && tension_armed_;
  ```
- 输出：`out.track_target` → `pitch_.Axis().TrackRamp(out.target_m, out.speed_mps)`；`out.stop_hold` 或门控下降沿且 `pitch_rate==0` 时 `pitch_.Axis().HoldPosition()`（推摇杆/手动接管时不覆盖摇杆）；门控下降沿 `tension_aim_.Reset()`；保持 4 条 ≤64 B 边沿日志。

### 3.6 DartStudio `tools/dart_studio/web/index.html`（+ 按需 `style.css`）
- 不改协议/后端。`computeTensionGate(d)` 8 项（见对比表 #4）：
  - 手动模式 `d.mode===1`
  - 瞄准组（左拨杆上）`((d.rc_switches>>2)&3)===2`
  - pitch 摇杆回中 `Math.abs(d.rc_right_y)<=0.05`
  - 已上膛锁止 `d.latch_state===1`
  - pitch 已回零 `(d.homed_mask&4)!==0`
  - 无故障/无急停/非比赛占用 `d.fault===0 && (d.safety_flags&6)===0`（遥控离线会置 fault!=0）
  - 流程空闲 `(d.safety_flags&32)===0`
  - 滑块未托持 `(d.safety_flags&1)===0`
- 门控不满足时「应用目标」禁用；`applyTensionTarget()` 入口再复查 `gate.all`，不满足只 log 警告、不下发 `48`。`停止闭环（写 48=0）` 始终可点。
- 状态徽章文案按连续调节更新：`未启用/连续调节中/终点确认中/已到位/触及软限位/测力失效`。
- 保留 5q 映射表/距离滑条/直输/采数/提示；常驻提示改：先上膛回顶(`latch=1`)、手动 Aim 组（左拨杆上）、摇杆回中，门控全绿后再点应用；切组/退膛/推摇杆会立即停且切回不会自启动，需重新应用。

### 3.7 文档
- `README.md` 同步拉力闭环门控、连续调节、参数写入门控、台架步骤与安全提示。
- `handoff.md` 主对话实施后更新（5q 硬伤与 5r 修复、烧录/台架结果）。

## 四、改动文件

**修改**
- `dart-fw/Modules/local/DartLauncher/src/motor_axis.hpp`、`src/motor_axis.cpp`
- `src/dart_params.hpp`
- `src/tunable_params.hpp`、`src/tunable_params.cpp`
- `src/tension_aim.hpp`、`src/tension_aim.cpp`
- `src/hw/host_port.hpp`、`src/hw/host_port.cpp`（仅 CommitParams/序号透出）
- `src/hw/launcher_hw.hpp`、`src/hw/launcher_hw.cpp`
- `test/host_test.cpp`
- `README.md`
- `tools/dart_studio/web/index.html`（及按需 `web/style.css`）
- `handoff.md`（主对话）

**严禁改**：`src/safety.*`、`src/launch_sequence.*`、`src/match_flow.*`、`src/mode_logic.*`、`src/host_protocol.*`、`src/vision_aim.*`、`src/hw/tension_port.*`、`server.py/protocol.py/transport.py/scope.js/twin.py`、`xrobot.lock`、YAML、`User/xrobot_main.hpp`；**严禁运行 `xrobot setup/gen`**；不改遥测帧布局。

## 五、阶段划分

1. **阶段 1（纯逻辑）**：`MotorAxis::TrackRamp`、`TunableParamStore` 白名单+序号、`TensionAim` Track/Confirm/Hold、`dart_params` 常量。
2. **阶段 2（适配层+主机测试）**：`HostPort`/`LauncherHardware` 门控、武装、刹停；`host_test.cpp` 更新 `TestFiveQ` 并加 `TestFiveR`；跑 host_test/hx711/纯逻辑依赖检查。
3. **阶段 3（固件构建）**：删旧 `app_main.cpp.obj` 强制重编（防 `sizeof(DartLauncher)` 变化踩 bss），`cmake --build --preset debug -j 1` 零错模块零警告，记录 RAM/FLASH/ELF/BIN SHA-256。
4. **阶段 4（DartStudio）**：改 `web/index.html`(+`style.css`)；Windows `node --check` 内联脚本；`unittest test_protocol test_sessions` 13 OK。
5. **阶段 5（审查+推送+同步）**：reviewer 独立复核（重点：上膛态动 pitch 安全边界、48..50 白名单是否绕过其它参数、单次武装、连续控制无振荡、遥测未改）；`APPROVED` 后推 `li718peizhe/feibiao` main（不 force），同步小电脑（保留本地 6 修改文件与 telemetry 数据，Chrome 刷新），本机源同步；更新 `handoff.md`。
6. **阶段 6（用户台架）**：烧 5r BIN（1000 kHz `reset halt` 序列，退膛/无镖/手离开/前方无人；烧录前先确认旧 `48` 不会自动跑：新固件开机 48=0、武装清零）→ 回零 → 空上膛 `latch=1` → 手动 Aim 组 → 台架验收。

## 六、验证与验收

### 6.1 主机测试
1. `TrackRamp`：斜坡运行中多次更新 `end_/rate_`，`Target()` 单调平滑不回退、不越限、`Jog(0)` 不打断、`RampTo` 语义不变。
2. 参数门控：`Latched+Manual+Aim` 写 `48=175` Ok 且 `CommitSwap` 成功、seq 递增；`Latched+Manual+Slider` 或 `Released+Manual+Aim` 写非零 48 → `ForbiddenState`；`Latched + 普通参数(YawPosKp/PitchPosKp)` 仍 `Forbidden`；`Latched+Powerless/Slider` 写 `48=0` Ok；`ResetAll` 仍拒绝。
3. 连续闭环仿真（皮筋 0.33 N/mm、量化 2.06 N/raw、150 ms 采样）：164.8N→179.5N 无中间 `stop_hold`、接近目标速度递减、Confirm 后 `Reached`→`Hold`、无超调；Hold 后力漂 -3N 不追；15m 顶 +95 mm `LimitHit`；单站无效/过期/1200 ms 无新样本 `SensorStale`；25s `Stopped`。
4. 门控与武装：门控下降沿 `HoldPosition()+Reset()`；切组/推摇杆/退膛后 `tension_armed_` 清零，切回 Aim 组不自启动，必须新写 48 才启动；参数版本变化 Reset。
5. 规范：`src/` 无新增宏/vector/function/异常/RTTI，纯逻辑依赖检查零输出，日志 ≤64 B；`host_test` PASS、`hx711_port_test` PASS 2193。

### 6.2 固件与 DartStudio
- `cmake --build --preset debug -j 1` 零错、模块零新 warning；`app_main/launcher_hw/tunable_params/tension_aim/motor_axis/host_port` 等 obj 实打实重编；记录 RAM/FLASH/ELF/BIN SHA-256。
- DartStudio 13 tests OK、`node --check` 通过；小电脑 GET `/` 与 `/style.css` 含新门控项与提示；页面同时保留 BIAO 面板与拉力页。

### 6.3 台架验收（用户，不带镖/前方无人）
1. 无镖全轴回零 → 滑块组拨轮下 2 s 空上膛 → `latch_state=1 (Latched)`、滑块回停靠位、双端力进入 160~190 N 区。
2. 在滑块组：UI「瞄准组（左拨杆上）」红、应用灰置；在线调参写 `48=170` 应返回 `FORBIDDEN_STATE`。切到手动 Aim 组（右中左上、摇杆回中）：门控全绿且 pitch 保持静止（不自启动）。
3. 直输「当前均值 + 6 N」点应用目标：pitch **连续平滑向下**（无顿挫停顿）、近目标减速停稳、误差 ≤±1.5 N、串口见 `拉力到位`、`fault=0`；再设「当前均值 −6 N」反向平滑向上到位。
4. 中途切到滑块组 → pitch 立即停；切回 Aim 组 → 保持静止不自启动；中途推右手 Y → 摇杆接管、松手保持不恢复；途中点停止（48=0）→ 立即停且参数返回 Ok。
5. 滑条 15.0 m → 到 +95 mm 软限位平滑停住报 `拉力触限`、`fault=0`；退膛后门控变红（未上膛）。
6. 全程 `fault=0`、无异常噪音/过热；记录 `pitch_cmd`/电流、日志与结果。

## 七、风险与需人工确认（默认按此执行）

1. **上膛态自动调 pitch 的机械负载**：皮筋 160~200 N 下丝杠带载；与目前手动 Aim 组上膛后手推摇杆调 pitch 物理动作一致、限速 ≤10 mm/s；台架先用 ±5~6 N 小幅、观察 `pitch_cmd`/声音/温度，异常立写 48=0 或切组。
2. **只允许 `Latched`**：`Released/Unknown` 均拒绝闭环（避免松弦态追不到目标一路顶限位）；若现场需要在松弦态试 20~30 N 小力，另议。
3. **非 Aim 组/未上膛写非零 48 直接拒绝**：不缓存、不自动启动；切组后需在门控全绿时重新点「应用目标」。停止写 `48=0` 始终放行。
4. **RS485 滞后/微过冲**：已用 EMA + 比例减速 + Confirm+2 次补调；仍过冲可在线调小 `50 kTensionPitchGain`（如 0.0025→0.0018）。
5. **构建踩 bss**：`sizeof(DartLauncher)` 变化，必须强制重编 `app_main.cpp.obj`；不改遥测/安全/流程文件。
6. **本次不解决**：皮筋蠕变追踪、距离映射表重拟合（今晚采数后另做）。

# 任务 5q 实施方案（B 版 / 独立 Planner）：拉力瞄准闭环（距离→拉力→pitch）

- **日期**：2026-12-24
- **范围**：仅规划文档；不改代码、不编译、不烧录、不 push。
- **基线**：`dart-fw/Modules/local/DartLauncher` 分支 `snapshot/local-working-copy`（HEAD `731573c`），`tools/dart_studio` 现行版本。

---

## 1. 背景与现状核对

基于对固件与上位机源码的直接核查，关键现状如下：

1. **RS485 拉力只读链路与换算**
   - `src/tension_modbus.hpp:7-8` 定义右站 `kTensionRightAddr = 1`、左站 `kTensionLeftAddr = 2`。
   - `src/hw/tension_port.hpp:12-25` 定义 `TensionChannel`（含 `raw/samples/timeouts/exceptions/errors/age_ms/valid`）与 `TensionSnapshot`；`src/hw/tension_port.cpp:126-130, 475-494` 由低优先级后台线程轮询双站，9600 bps 下 `kSlowResponseTimeoutMs = 80 ms`、`kSlowTurnaroundMs = 15 ms`（`tension_port.cpp:10-12`），`Read()` 加锁返回最新快照及 `age_ms`。
   - `src/hw/launcher_hw.cpp:754-759` 将双站原始值换算为 0.1 N 写入 `TelemetryFast`：左端 `(raw + 5) * 20.6`（即 `(raw + 5) * 2.06 N`），右端 `(raw + 4) * 20.6`（即 `(raw + 4) * 2.06 N`）。双端观测力分别上报，**不得把标量和称为合力**。
   - **关键量化约束**：当前变送器标定斜率约 `2.06 N/raw`（整数 raw），单端分辨率为 `2.06 N`，双端算术均值 `(F_L + F_R) / 2` 的最小量化步进为 **`1.03 N`**。

2. **`pitch` 轴行程、限速与松手保持行为**
   - `src/dart_params.hpp:108-112, 205-206, 270`：`kPitchTop = 0.100 m`，`kPitchTravel = 0.180 m`，`kPitchEndMargin = 0.005 m`，下软限位 `kPitchBottom = -0.075 m`，上软限位 `kPitchTopLimit = +0.095 m`；到位阈值 `kPitchTolerance = 0.0005 m`（0.5 mm）、`kPitchVelocityTolerance = 0.002 m/s`；手动点动上限 `kManualPitchSpeed = 0.01 m/s`（10 mm/s）。
   - `src/hw/launcher_hw.cpp:97-105`：`PitchConfig()` 设置 `hold_on_release = true`。
   - `src/motor_axis.cpp:27-39, 77-82`：`RampTo(target, rate)` 置 `active_ = true, jogging_ = false`；回零后且 `hold_on_release = true` 时，`Manual()` 每 10 ms 调用的 `pitch_.Axis().Jog(0)`（`launcher_hw.cpp:1224`）不会打断正在运行的 `RampTo`。**注意反面**：一旦外部门控撤回（例如从 `Aim` 组切到 `Slider` 组、或上位机点「停止」），若不显式调用 `HoldPosition()`，残留的 `RampTo` 会继续走到旧终点。

3. **在线调参与协议现状**
   - `src/tunable_params.hpp:12-56`：现有 `ParamId 1..36`（36 项）+ `45..46`（5m 的 `VisionYawGain`/`VisionAimTolerance`），共 38 项；`37..44` 保留给 5l。
   - `src/tunable_params.cpp:83-92`：`CanWriteParams(gate)` 要求 `Mode::Powerless || Mode::Manual`、无故障、未上膛（`latch_state != LatchState::Latched`）、非 `match_override`/`estop`/`busy`/`homing`/`cocking`/`decocking`/`slider_must_hold`。
   - `src/hw/host_port.cpp:130`：`ParamList` 响应缓冲为 `std::array<float, 48> cur_vals{}`，当前 38 项未满，但叠加 5l（8 项）+ 5p + 5q 后将逼近/超过 48，需一并扩至 64。
   - `src/hw/launcher_hw.cpp:555-569`：每 10 ms 拍依次执行 `Manual()` → `UpdateVisionAim()` → `sequence_.Tick()` → `RefreshState()` → `host_port_.CommitParams()`。写入同名同值参数也会置 `pending_swap_ = true` 并递增 `active_version_`（`tunable_params.cpp:261-263, 281-283`）。
   - `src/host_protocol.hpp:115-160`：`TelemetryFast` 固定 103 B，已含 `pitch_target/pitch_pos/pitch_vel/pitch_cmd`、`rs485_l/r_raw`、`rs485_l/r_force_x10`、`mode/fault/latch_state/homed_mask/safety_flags`。

4. **视觉闭环先例与上位机现状**
   - `src/vision_aim.{hpp,cpp}` + `LauncherHardware::UpdateVisionAim()`（`launcher_hw.cpp:809-851`）已确立「纯逻辑状态机 + 10 ms 拍 + `RampTo` 限速 + 稀疏 ≤64 B 日志 + 永不产生 `SafetyFault`」范式。
   - `tools/dart_studio/server.py:184-187` 已有 `param_set` WebSocket 动作；`web/index.html:191-205, 546-555, 879-931` 支持右侧标签页扩展及按固件参数表动态生成调参项（注意 `submitParam()` 第 883 行对 >50% 幅度修改会弹确认框）。

5. **已有「拉力—落点」实测数据与物理方向**
   - 现有仅 3 组代表点且口径不一（见 `handoff.md:13, 23-24`）：
     - `16.2 m`（1.4 m 高靶心命中，出镖仰角 37°）：`pitch = 89.60 mm`，L=166.9 N / R=162.7 N（均值 **164.8 N**）；
     - `21.4 m`（地面落点）：`pitch = 50.52 mm`，L=181.8 N / R=177.2 N（均值 **179.5 N**）；
     - `22.39 m`（地面落点）：`pitch = 27.72 mm`，L≈188 N / R≈183 N（均值 **185.5 N**）。
   - 方向与刚度：`pitch` 增大（上移趋向 `+95 mm`）→ 拉力减小；`pitch` 减小（下移趋向 `-75 mm`）→ 拉力增大；局部刚度约 `-0.27 ~ -0.38 N/mm`（即 `Δpitch/ΔF ≈ -2.6 ~ -3.7 mm/N`）。
   - `15 m` 外推预计需要 `pitch > +95 mm`，会触及上软限位 `kPitchTopLimit`，存在机械不可达可能。

---

## 2. 目标与非目标

### 目标
1. 今晚交付一套**可用、安全、可在线调参**的「距离→拉力→pitch」预紧闭环：在 DartStudio 拉动 15–25 m 距离滑条并点击应用后，固件自动将 `pitch` 丝杠调至目标拉力附近并停稳。
2. 兼顾今晚「拉力—落点」继续采数据：上位机支持**距离映射模式**与**直输目标拉力模式**，映射表可随时在前端编辑调整，不需重编烧录固件。
3. 不新增/不重排 `TelemetryFast` 字段，不新增二进制帧类型，复用现有 `PARAM_SET` / `PARAM_ACK` 通道。
4. 严格守住全部安全红线：闭环永不产生 `SafetyFault`，上膛态绝不移动 `pitch`，遥控点动可随时无条件抢占。

### 非目标
1. **不参与**发射、上膛、退膛、装填、比赛流程及任何 `Safety`/`FireBlocker`/`Aimed()` 判定（`Aimed()` 仍只看 yaw/pitch 位置与速度，不看拉力）。
2. **不做**自动模式下发前自动调拉力（类似 5o）；本期仅在手动调试/准备阶段使用。
3. **不做**复杂弹道物理建模或自动拟合，今晚仅用分段线性占位表 + 明确提示，待采完数据再迭代。
4. **不做**参数 Flash 持久化（沿用 RAM 调参，复位恢复默认 `TensionTargetN = 0` 即关闭闭环）。
5. **不修改** RS485 标定系数或 5l 预留参数槽位 `37..44`。

---

## 3. 设计选择与理由

### 3.1 闭环位置：固件闭环 + 上位机映射（推荐）

| 方案 | 优点 | 缺点 / 风险 |
|---|---|---|
| **固件跑力→pitch 闭环，上位机只做距离→拉力映射（选定）** | 1. 10 ms 拍直接读取实时 `latch_state/mode/group/pitch_rate/fault/sequence.Busy`，断链或浏览器卡顿零失控风险；<br>2. 复用 `PARAM_SET`，零协议扩展、零遥测布局改动；<br>3. 距离→拉力曲线留在上位机，今晚边采数据边改表无需重烧固件；<br>4. 沿用 `VisionAim` 纯逻辑模式，主机单测可覆盖全部边界。 | 需编一次固件并烧录（注意重编 `app_main.cpp.obj`）。 |
| 上位机跑闭环发 pitch 命令 | 无需改固件算法。 | 现有 `ActuatorCmd (0x40)` 不支持 pitch，仍需改固件与协议；且 USB/WS 延迟 + 断链保底复杂，安全性弱于固件闭环。 |

### 3.2 控制量：双端观测力算术均值（双站均有效才参与）

- 定义观测量：`F_obs = 0.5 * (F_L + F_R)`，其中 `F_L = (left.raw + 5) * 2.06`、`F_R = (right.raw + 4) * 2.06`（与 `launcher_hw.cpp:758-759` 同源，可抽成纯逻辑辅助函数避免公式分叉）。
- **命名口径**：始终称「双端观测均值」，**绝不称合力**；遥测与记录仍分别保留 `F_L`、`F_R`。
- **双站强制有效（不做单边静默降级）**：实测左右存在约 4–5 N 固定差值（折合 pitch 约 15–18 mm）。若中途单站超时而静默切单边，`F_obs` 会阶跃跳变 ~2.3 N，引发 ~8 mm 误动作。因此要求 **左右两站同时满足 `valid && samples > 0 && age_ms <= 500 ms`**，任一不满足即视为测力失效，停止新步进并进入 `Hold`（记录稀疏日志，不报故障）。

### 3.3 控制律与默认参数：步进—停稳—采样—比例前馈修正

不采用连续 PID（RS485 9600 bps 轮询仅 ~5–10 Hz、存在滤波滞后与 `1.03 N` 量化阶梯，连续 PID 易极限环振荡）。采用与 `VisionAim` 同构的**步进—停稳—采样修正**：

- **步进公式**：
  - 误差 `err_n = target_n - F_obs`（N）。
  - 步长 `delta_m = Clamp(-gain_m_per_n * err_n, -kTensionAimMaxStepM, +kTensionAimMaxStepM)`。
  - 目标位置 `desired_m = Clamp(in.pitch_target + delta_m, in.pitch_min, in.pitch_max)`。
  - 若 `|desired_m - in.pitch_target| >= 1e-4 m`（0.1 mm），执行一次 `pitch_.Axis().RampTo(desired_m, kTensionPitchSpeed)`。
- **默认参数表**（均放 `src/dart_params.hpp`，关键 3 项进在线调参）：

| 参数 | 默认值 | 理由 / 物理依据 |
|---|---|---|
| 控制拍周期 | `10 ms` | 与 `UpdateVisionAim()` 同拍（`launcher_hw.cpp:555`）。 |
| `kTensionPitchSpeed` | `kManualPitchSpeed` (`0.01 m/s`) | 严格不超回零后手动点动上限 10 mm/s。 |
| `kTensionPitchGain`（在线可调） | `0.0025 m/N` (`2.5 mm/N`) | 实测物理柔度约 `2.6~3.7 mm/N`，取 ~75% 欠松弛系数，单调收敛无超调；置 `0` 可安全冻结。 |
| `kTensionAimMaxStepM` | `0.015 m` (`15 mm`) | 单步最多走 1.5 s（约改变 4–5.5 N），防止偶发跳变大幅拉扯皮筋。 |
| `kTensionAimToleranceN`（在线可调） | `1.5 N` | 必须大于双端均值量化步进 `1.03 N`，避免相邻 raw 间来回拉锯；后续若改变送器小数位可在线收紧至 `0.5 N`。 |
| `kTensionAimSettleStableMs` | `100 ms` | `pitch_.Axis().Settled(kPitchTolerance, kPitchVelocityTolerance)` 连续满足 100 ms。 |
| `kTensionAimSettleDelayMs` | `300 ms` | 停稳后等 RS485 内部滤波与丝杠/皮筋瞬态稳定再采样。 |
| `kTensionAimSampleFrames` | `4` 帧 | 采 4 次双站新样本（`left.samples` 与 `right.samples` 较上一次有更新）求均值，抑制 1-LSB 抖动。 |
| `kTensionAimFreshMs` | `500 ms` | 双站任一 `age_ms > 500 ms` 判测力过旧。 |
| `kTensionAimCollectTimeoutMs` | `1200 ms` | 9600 bps 双站轮询周期约 100–200 ms，4 帧约 0.4–0.8 s，超时则判 `SensorStale` 停机进 `Hold`。 |
| `kTensionAimSettleTimeoutMs` | `4000 ms` | 单步 15 mm @ 10 mm/s 需 1.5 s，4 s 仍未停稳判 `Stopped` 进 `Hold`。 |
| `kTensionAimMaxMoves` | `14` 次 | 14 × 15 mm = 210 mm，覆盖 pitch 全行程 170 mm（`-75 ~ +95 mm`）加微调余量；超次判 `Stopped` 进 `Hold`。 |
| 总会话超时 `kTensionAimTotalTimeoutMs` | `25000 ms` | 全行程 17 s + 采样停顿余量，防任何异常长时占轴。 |

- **到位后 `Hold` 不自动追蠕变**：进入 `Hold` 后保持当前 `pitch` 目标静止，**不因皮筋缓慢松弛而自动重新步进**（避免采数据或准备上膛前丝杠自己悄悄下移）。需要重新调节时，上位机再次下发 `PARAM_SET(TensionTargetN, val)`（即使同值，也会递增 `active_version_` 触发 `tension_aim_.Reset()` 开启新一轮）。

### 3.4 状态机与全部门控

- **纯逻辑状态机**（`src/tension_aim.{hpp,cpp}`，零 LibXR/HAL/FreeRTOS 依赖）：
  - `Disabled`：门控不满足或 `target_n <= 0` 或 `gain == 0`。
  - `WaitSettle`：等待 `pitch_settled` 连续满 100 ms；单步停稳超时 4 s → `Hold`（`Event::Stopped`）。
  - `WaitDelay`：等待 300 ms 稳定期；期间若 `pitch_settled` 丢失则退回 `WaitSettle`。
  - `Collect`：校验双站新鲜度，收集 4 帧有效双站样本求 `F_obs` 均值；
    - 若 `|err_n| <= tolerance_n` → `Hold`（`Event::Reached`）；
    - 若 `moves_ >= max_moves` 或总时长 `>= 25 s` → `Hold`（`Event::Stopped`）；
    - 若按符号计算并经 `[pitch_min, pitch_max]` 夹紧后 `|desired - pitch_target| < 1e-4` → `Hold`（`Event::LimitHit`）；
    - 否则输出 `set_target = true, target_m = desired`，`++moves_`，回到 `WaitSettle`。
  - `Hold`：保持静止，不发新 `RampTo`，等待 `Reset()` 或参数版本变化。

- **全部门控汇总（`LauncherHardware::UpdateTensionAim()`，须全部为真 `allow` 才为真）**：
  1. `kPitchInstalled`（已装 pitch）；
  2. `pitch_.Axis().Homed() && !Homing(pitch_.Axis())`（pitch 已回零且不在回零中）；
  3. `command_.mode == Mode::Manual`（**仅手动模式**，无力/自动模式一律禁用）；
  4. `command_.group == ManualGroup::Aim && command_.pitch_rate == 0.0`（仅手动 Aim 组且右手 Y 摇杆回中；推摇杆或切组立刻抢占）；
  5. `state_.latch_state != LatchState::Latched`（**上膛硬禁令**；操作规程同步要求调拉力前确认已退膛）；
  6. `!sequence_.Busy() && !Safety::SliderMustHold(state_)`（无流程运行、滑块未托持受力）；
  7. `state_.fault == SafetyFault::None && !command_.estop && !command_.match_override && !command_.leave_manual`（无故障、无急停、无比赛占用、非切离手动边沿）；
  8. `state_.remote_online`（遥控在线，确保物理紧急接管链路有效）；
  9. `active_params_.tension_target_n > 0.0f && active_params_.tension_pitch_gain > 0.0f`。

- **门控撤回时急停斜坡**：记录 `prev_tension_allow_`；当发生 `prev_tension_allow_ && !allow` 且 `kPitchInstalled && pitch_.Axis().Homed() && !Homing(pitch_.Axis()) && !sequence_.Busy() && command_.pitch_rate == 0.0` 时，立即调用 `pitch_.Axis().HoldPosition()`，确保切组或点「停止」时正在走一半的 `RampTo` 立刻停在当前位（不依赖 15 mm 走完）。

### 3.5 符号与限位安全

- **符号核对**：`err_n = target_n - F_obs`。
  - `target_n > F_obs`（拉力偏小）→ `err_n > 0` → `delta_m = -gain * err_n < 0` → `pitch` 向下（趋向 `-0.075 m`）→ 皮筋拉紧 → 拉力增大。
  - `target_n < F_obs`（拉力偏大）→ `err_n < 0` → `delta_m = -gain * err_n > 0` → `pitch` 向上（趋向 `+0.095 m`）→ 皮筋放松 → 拉力减小。
- **双层软限位**：`TensionAim` 内部以 `in.pitch_min` / `in.pitch_max`（即 `kPitchBottom = -0.075 m` / `kPitchTopLimit = +0.095 m`）夹紧并检测饱和；`MotorAxis::RampTo()`（`motor_axis.cpp:32`）再次硬件级软限位夹紧。
- **不写防御性代码**：仅在外来输入处（`TunableParamStore::SetParam` 的 `isfinite`/范围检查、`TensionPort` 帧解析）校验，纯逻辑内部假设输入合规。

### 3.6 参数编号与稀疏日志

- **参数编号规划**：
  - `37..44`：继续保留给 5l；
  - `45..46`：5m 已用（`VisionYawGain`、`VisionAimTolerance`）；
  - **`47`：保留给 5p**（`handoff.md:13, 22` 已规划 5p 固化 `0.05°` / 再捕获阈值 `0.10°`，预留 47 避免撞号）；
  - **`48..50` 分配给 5q**：
    - `ParamId::TensionTargetN = 48`（`"kTensionTargetN"`，`0.0f .. 230.0f`，默认 `0.0f`，`clamp_on_oob = true`；`0` = 关闭/停止）；
    - `ParamId::TensionToleranceN = 49`（`"kTensionAimToleranceN"`，`0.5f .. 10.0f`，默认 `1.5f`，`clamp_on_oob = true`）；
    - `ParamId::TensionPitchGain = 50`（`"kTensionPitchGain"`，`0.0f .. 0.010f`，默认 `0.0025f`，`clamp_on_oob = true`；`0` = 冻结）。
  - 同步将 `src/hw/host_port.cpp:130` 的 `cur_vals` 数组容量从 `48` 扩至 `64`。
- **稀疏日志（严格 ≤64 B，仅边沿触发）**：
  - `Reached`：`XR_LOG_INFO("拉力到位 %.1f/%.1fN pi=%.1fmm", avg_n, target_n, pitch_mm);`（~42 B）
  - `LimitHit`：`XR_LOG_WARN("拉力触限 %.1f/%.1fN pi=%.1fmm", avg_n, target_n, pitch_mm);`（~42 B）
  - `SensorStale`：`XR_LOG_WARN("拉力测力失效，闭环停止");`（~34 B）
  - `Stopped`：`XR_LOG_WARN("拉力闭环停止 %.1f/%.1fN", avg_n, target_n);`（~38 B）

---

## 4. 上位机 UI 与数据流（DartStudio）

### 4.1 协议与数据流（100% 复用现有通道）
- **下行**：完全复用 `server.py:184-187` 现有 `param_set`（`MsgType.PARAM_SET = 0x22`）：
  - 点击「应用目标」→ 发送 `param_set(48, target_n)`；
  - 点击「停止闭环」→ 发送 `param_set(48, 0.0)`；
  - **拖动距离滑条时不自动发包**，防止拖动过程中频繁触发运动；且「拉力控制」面板直接调用 `send({ action: "param_set", ... })`，绕开 `submitParam()` 的 50% PID 调参确认弹窗（0→170 N 必然超 50%）。
- **上行**：完全复用现有 103 B `TelemetryFast`（`rs485_l_force_x10`、`rs485_r_force_x10`、`pitch_pos`、`pitch_target`、`pitch_vel`、`mode`、`fault`、`latch_state`、`homed_mask`、`safety_flags`）与 `PARAM_ACK`（确认 `48` 写入成功或被 `ForbiddenState` 拒绝）。
- **无需改 `protocol.py` 和 `server.py` 帧格式**（仅前端 `web/index.html` + `web/style.css` 新增标签页即可；若需后端保存自定义标定表，可仅用浏览器 `localStorage` 零后端改动）。

### 4.2 距离→拉力占位映射表与 15 m 不可达提示
- **距离滑条范围**：`15.0 m ~ 25.0 m`，步进 `0.1 m`，配快捷按钮：`15.0 m`、`16.2 m (靶心实测)`、`21.4 m (地面)`、`22.4 m (地面)`、`25.0 m (基地)`。
- **内置初始占位点表（分段线性插值 + 边界外推，前端可编辑/增删/重置，存 `localStorage`）**：
  - `(16.2 m, 164.8 N, 口径="1.4m靶心实测", pitch≈89.6 mm)`
  - `(21.4 m, 179.5 N, 口径="地面实测", pitch≈50.5 mm)`
  - `(22.39 m, 185.5 N, 口径="地面实测", pitch≈27.7 mm)`
  - 边界外推：
    - `< 16.2 m`：按 16.2–21.4 m 斜率（`2.83 N/m`）向下外推，15.0 m 对应约 `161.4 N`；
    - `> 22.39 m`：按保守平均斜率（`3.35 N/m`，或可切换用末段斜率）向上外推至 25.0 m（约 `194.2 N`），并钳位在安全上限 `220 N` 内。
- **口径与外推提示**：页面顶部固定显示黄色提示条：「当前为 3 点混合口径占位曲线（16.2 m 为 1.4 m 靶心，21.4/22.39 m 为地面落点），待今晚补采修正」；落入 `<16.2 m` 或 `>22.39 m` 区间时高亮「外推区间（未实测）」。
- **15 m 机械不可达提示**：
  - 结合当前经验斜率估算所需 pitch：`est_pitch_mm = 89.6 - (target_n - 164.8) / 0.33`。
  - 当 `est_pitch_mm > 95.0`（或闭环已停在 `pitch_pos >= 94.5 mm` 且 `F_obs > target_n + tol`）时，醒目显示橙色告警：**「预计所需 pitch 超出 +95 mm 上软限位（约 XX mm），15 m 当前皮筋可能机械不可达；实际将停在 +95 mm 软限位，不会报错」**。

### 4.3 界面布局与采数辅助
- 在右侧 `.tab-bar` 新增「拉力控制」标签页（`#tabTension`），包含：
  1. **门控状态条**：实时检测 `手动模式`、`无故障`、`未上膛`、`pitch 已回零`、`流程空闲`、`滑块未受力`；任一不满足时给出中文原因并灰显「应用目标」（仍保留「停止闭环」可点）。
  2. **模式切换**：`距离滑条 (15–25 m)` / `直输目标拉力 (N)`（方便今晚按固定拉力阶梯打点）。
  3. **操作区**：「应用目标」按钮、「停止闭环」按钮（醒目红色）、最近一次 `PARAM_ACK` 结果回显。
  4. **实时观测卡片**：左端力 `F_L`、右端力 `F_R`、双端均值 `F_avg（非合力）`、目标力 `F_tgt`、偏差 `ΔF`、当前/目标 `pitch (mm)`、推断状态徽章（`未启用 / 调节中 / 已到位 / 触及软限位`）。
  5. **可编辑映射点表 + 一键抓拍采点行**：点击「记录当前点」抓取 `(时间, 距离输入, pitch_pos, F_L, F_R, F_avg)` 生成可复制 CSV 行，加速今晚数据整理。
- `classifyParamGroup()`（`index.html:924`）补充 `if (lower.includes("tension")) return "Tension 拉力";`，使 48..50 在「在线调参」页自动归组。

---

## 5. 改动文件清单与不改清单

### 需改动 / 新增文件
1. **固件纯逻辑（新增）**：
   - `dart-fw/Modules/local/DartLauncher/src/tension_aim.hpp`
   - `dart-fw/Modules/local/DartLauncher/src/tension_aim.cpp`
   - （`CMakeLists.txt` 使用 `file(GLOB ... CONFIGURE_DEPENDS src/*.cpp)`，无需改 CMake）
2. **固件参数与调参表**：
   - `dart-fw/Modules/local/DartLauncher/src/dart_params.hpp`：新增 5q 常量与默认参数。
   - `dart-fw/Modules/local/DartLauncher/src/tunable_params.hpp`：新增 `ParamId 48..50` 与 `RuntimeParams` 字段。
   - `dart-fw/Modules/local/DartLauncher/src/tunable_params.cpp`：补充 `kParamTable`、`ReadField`、`WriteField`。
3. **固件适配层**：
   - `dart-fw/Modules/local/DartLauncher/src/hw/host_port.cpp`：`cur_vals` 缓冲 `48 → 64`。
   - `dart-fw/Modules/local/DartLauncher/src/hw/launcher_hw.hpp`：新增 `TensionAim tension_aim_`、`bool prev_tension_allow_ = false`、`UpdateTensionAim()` 声明。
   - `dart-fw/Modules/local/DartLauncher/src/hw/launcher_hw.cpp`：在 10 ms 拍（`UpdateVisionAim()` 之后）调用 `UpdateTensionAim()`；`CommitParams` 成功后重置 `tension_aim_`；门控下降沿调用 `pitch_.Axis().HoldPosition()`。
4. **主机测试**：
   - `dart-fw/Modules/local/DartLauncher/test/host_test.cpp`：新增 `TestFiveQ()`。
5. **上位机**：
   - `tools/dart_studio/web/index.html`：新增「拉力控制」标签页、映射表逻辑、15 m 不可达提示与 `Tension` 参数分组。
   - `tools/dart_studio/web/style.css`：补充拉力控制面板少量样式。

### 明确不改清单
- `src/safety.{hpp,cpp}`、`src/launch_sequence.{hpp,cpp}`、`src/match_flow.{hpp,cpp}`、`src/mode_logic.{hpp,cpp}`（安全、流程、模式逻辑零触碰）。
- `src/host_protocol.{hpp,cpp}`、`tools/dart_studio/protocol.py`、`tools/dart_studio/server.py`（不新增帧类型，不改动 103 B `TelemetryFast` 布局）。
- `src/vision_aim.{hpp,cpp}`、`src/hw/tension_port.{hpp,cpp}`（不改动视觉闭环与 RS485 底层轮询）。
- `xrobot.lock`、YAML、CubeMX 生成文件（**严禁运行 `xrobot setup` / `xrobot gen`**）。

---

## 6. 测试与验证计划

### 6.1 主机单元测试（`test/host_test.cpp` 新增 `TestFiveQ()`）
1. **参数表与门控**：验证 `ParamId 48..50` 默认值、范围夹紧、`SchemaHash` 变化、`CanWriteParams` 在上膛/自动/忙/故障态拒绝写入。
2. **力方向（极性）**：
   - `target_n > F_obs`（需加力）→ 输出 `target_m < pitch_target`（向下移动），单步不超过 `15 mm`；
   - `target_n < F_obs`（需减力）→ 输出 `target_m > pitch_target`（向上移动）。
3. **收敛与量化防振荡**：`err_n` 逐轮缩小直至 `<= 1.5 N` 进入 `Hold` 且触发 `Event::Reached`；进入 `Hold` 后即使 `F_obs` 缓慢衰减 2 N 也不再自动触发新步进，直至 `Reset()`。
4. **软限位饱和（含 15 m 场景）**：`pitch_target` 已在 `+0.095 m` 且仍要求减力（`target_n < F_obs - tol`）→ 不发新目标、进入 `Hold`、`Event::LimitHit`、无故障；下限 `-0.075 m` 同理。
5. **测力失效与单边失效**：左或右 `valid=false`、`samples=0`、`age_ms > 500 ms` 或 `Collect` 超时 `1200 ms` → 停止步进进入 `Hold`、`Event::SensorStale`。
6. **门控与中断**：`allow=false` 立即回 `Disabled`；`target_n=0` 或 `gain=0` 不发 `RampTo`；`max_moves` 超限与 25 s 总超时均安全停止。

### 6.2 纯逻辑依赖检查与固件构建核对
- **纯逻辑检查**：确认 `src/tension_aim.{hpp,cpp}` 不含任何 LibXR / STM32 HAL / FreeRTOS 头文件（可在主机端独立编译通过）。
- **固件构建与 `app_main.cpp.obj` 重编核对**：
  - 因 `LauncherHardware` 新增成员导致 `sizeof(DartLauncher)` 变化（历史上 5c 曾因漏编 `app_main.cpp.obj` 踩坏 `.bss` 触发 `HardFault`，见 `handoff.md:116`），构建时**必须确认 `app_main.cpp.obj` 被重新编译**（必要时先删除旧 `app_main.cpp.obj` 再执行常规 CMake/Ninja 构建，绝不跑 `xrobot setup/gen`）。
  - 跑通 `host_test.exe`、`hx711_port_test.exe` 与 `tools/dart_studio` 既有 pytest/unittest（`test_protocol.py`、`test_sessions.py`）。

### 6.3 台架验收与今晚采数口径
1. **台架安全验收（不带镖、已退膛、前方无人）**：
   - 回零后切手动 Aim 组，下发 `ParamId 50 = 0`（冻结），验证「应用」不移动 pitch；恢复默认 `0.0025`。
   - 用直输拉力模式设当前力 ±4 N，确认 pitch 方向正确（加力往下、减力往上）、速度 ≤10 mm/s、收敛后停稳且 `fault = 0`。
   - 运动中途推右手 Y 摇杆、切组、点「停止闭环」，确认 pitch 立即停住或被摇杆接管。
   - 切自动模式或模拟上膛态，确认 `PARAM_SET` 返回 `ForbiddenState` 且 pitch 不动。
   - 拉滑条到 `15.0 m`，确认前端显示超软限位提示，且 pitch 到达 `+95 mm` 后平滑停住不报故障。
2. **今晚采数口径**：
   - 每发统一记录：`目标类型（1.4 m 靶心 / 地面落点）`、`出镖仰角`、`pitch_pos (mm)`、`左端力 F_L (N)`、`右端力 F_R (N)`、`双端均值 F_avg (N)`、`实测落点距离 (m)`、`皮筋累计发数`。
   - 靶心与地面落点分表标记，不再混用线性外推。

---

## 7. 风险与回滚

| 风险 | 缓解措施 |
|---|---|
| 皮筋刚度非线性或不同老化阶段刚度偏离 `0.33 N/mm` | `kTensionPitchGain` 设为 `ParamId 50` 可在线调；默认取欠松弛 `2.5 mm/N` + 单步 `15 mm` 上限，刚度差 2 倍仍可单调收敛。 |
| 15 m 在当前皮筋下超出 `+95 mm` 上软限位 | 固件软限位保护 + `LimitHit` 停机不报故障；UI 提前按估算 pitch 标黄提示；机械需换较松皮筋或调初装预紧。 |
| 上电未探测时 `latch_state == Unknown` 误调 pitch | 文档与 UI 提示「调拉力前确认已退膛未上膛」；若用户倾向更保守，可拍板改为仅 `Released` 允许（见第 8 节）。 |
| 增量构建漏编 `app_main.cpp.obj` 导致开机 `HardFault` | 构建步骤强制检查/删除 `app_main.cpp.obj` 后重编并核对 `.map` 中 `DartLauncher` 尺寸。 |

**回滚策略**：
- **运行期秒级回退**：在 DartStudio 点击「停止闭环」或写 `ParamId 48 = 0` / `ParamId 50 = 0`（或板断电复位），闭环立即完全失效，恢复纯手动点动 pitch。
- **固件级回退**：重新烧录当前 5o 稳定镜像（`731573c`，`DevC.bin` 259,396 B）；DartStudio 前端可独立 `git checkout` 回退。

---

## 8. 需要用户 / 主对话拍板的点（按影响排序，共 3 条）

1. **`latch_state == Unknown` 时是否允许调拉力**：
   - B 版建议：允许 `Unknown` 与 `Released`（仅禁止 `Latched`，与 `CanWriteParams` 一致），上电回零 pitch 后无需先跑滑块探测即可调拉力，适合今晚快速采数；
   - 更保守备选：仅允许 `LatchState::Released`（开机必须先探测确认未上膛才允许闭环移动 pitch）。
2. **手动模式门控是否限定在 `ManualGroup::Aim`**：
   - B 版建议：限定 `Mode::Manual && ManualGroup::Aim`（与 5m `VisionAim` 一致，右手摇杆随时可直接抢占 pitch，切到 Slider/Loading 组即物理停机）；
   - 宽松备选：任意 `ManualGroup` 均允许（操作手切到 Slider 组准备上膛时上位机仍可调 pitch，但需确认无误触风险）。
3. **到位进入 `Hold` 后是否自动追踪皮筋松弛（蠕变再捕获）**：
   - B 版建议：**不自动追蠕变**，到位即停，需再调时重新点「应用目标」（避免采数据或上膛前丝杠悄悄蠕动）；
   - 备选：仿照 `VisionAim` 增加 `Reacquire` 阈值（如误差重新超过 `3.0 N` 自动补拉）。

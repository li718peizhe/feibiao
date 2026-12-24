# 任务 5s：拉力控制改「退膛空载定位 + 上膛测力校验 / 跨周期自学习偏置（R2R）」

状态：**已规划**（A/B 合稿定稿；基线：模块 5r `f6bbb35` + DartStudio 5r，`feibiao main b391830`；板上仍为 5q，5r 未烧录即作废，由 5s 在其上修改）

## 一、背景与硬约束（2026-12-24 用户确认）

1. 用户确认：拉力调节只有 `pitch` 单个电机；**上膛后电机拉不动皮筋**，5r「上膛（Latched）后左拨杆上 Aim 组应用目标调力」不可行；5r 不烧录，5s 在其上改。
2. 退膛/松弦（`latch_state == Released`）时 pitch 空载可自由移动；但此时双端测力只有 15~35 N（2.06 N/raw 量化粗 + 停靠摩擦），不能做 160~190 N 发射预紧力闭环，只适合断筋/异常判断。
3. 发射预紧力只在空上膛（`Latched`）后可测，且与 pitch 位置有可重复的标定关系（默认映射表 3 点均含 `pitch_mm`）：16.2 m / 164.8 N / 89.6 mm；21.4 m / 179.5 N / 50.5 mm；22.39 m / 185.5 N / 27.7 mm；局部柔度约 0.33 N/mm（≈3.0 mm/N），皮筋衰减/换筋会漂移。
4. 用户确认按 planner 建议的 **方案 1 + 切法 3**：退膛空载位置定位 + 上膛测力校验与 Run-to-Run 偏置补偿；**固件极简**（只做位置定位与安全门控），距离→力→pitch 映射与 R2R 偏置全放 DartStudio，今晚采数不改烧固件。

流程：`退膛（latch=2）→ 手动 Aim 组摇杆回中 → 应用目标（pitch 空载 10 mm/s 走到目标位置）→ 上膛（latch=1）→ 上位机自动抓拍稳态实测力校验并更新偏置（绝不自动动机构）→ 发射/采数 → 退膛 → 下次应用自动带偏置`。

## 二、方案对比与采纳

| # | 分歧点 | A 版（主对话） | B 版（planner） | 采纳与理由 |
|---|---|---|---|---|
| 1 | 参数与停止语义 | 保留 `48 kTensionTargetN`、`49/50`，新增 `51 kTensionPitchTargetM`；UI 先写 51 再写 48 | 直接复用重构 `ParamId 48 = kTensionPitchTargetMm`（mm，范围 `-100..120`，默认 `-100`，clamp）；`<= -99` 约定停止；移除固件不用的 `49/50`；参数表 41→39 | **采纳 B**。关键：`0.0 mm` 是合法 pitch 位置（25 m 附近），不能像拉力 N 那样用 0 当停止哨兵；`-100` 作停止哨兵且 `> -99` 为有效位置。单参数写入无「51 与 48 先后顺序」时序窗口，且删掉两个死参数。A 的 51+48 方案不采纳 |
| 2 | 位置定位状态机 | `Disabled→Moving→Hold`；进入输出一次 `RampTo(10 mm/s)`；到位 `Reached`、超软限位 `LimitHit`、25 s `Stopped` | 同上，且 `pitch_settled` 连续保持 100 ms 才判到位 | **采纳 B**（100 ms 连续稳定去抖，防瞬态误判）；A 的 25 s 总超时/夹紧一致 |
| 3 | 门控与刹停 | 锁止条件改回 `latch==Released`；保 8 项门控、单次武装、下降沿 `HoldPosition()+Reset()`、推摇杆不覆盖 | 同 A，且门控增 `target_mm > -99`；`falling` 时再做 `Homed && !Homing` 保护 | **采纳 B**；与 5r 的单次武装/切回不自启一致 |
| 4 | 边沿日志 | `拉力预紧到位/触限/停止` | `预紧到位 pi=%.1fmm(目标%.1f)`、`预紧触限 pi=%.1fmm(请求%.1f)`、`预紧定位超时 pi=%.1fmm` | **采纳 B**（更短更明确，均 ≤64 B） |
| 5 | 距离/力→pitch 映射 | 距离→力后按 force→pitch 插值（与 B 一致）；曾考虑直接按 distance→pitch | 距离先按原表 `distance→force`，再用带有效 `pitch_mm` 点按 `force→pitch_mm` 分段线性插值；超出按 `-3.0 mm/N` 外推；不足 2 点退化为单点+斜率；最终 `pitch_cmd = base + r2r_bias`，预览拆解显示 | **采纳 B**；距离/直输力统一走 `force→pitch`，避免两套口径 |
| 6 | R2R 偏置算法 | 0.5 N 死区、阻尼 1.0、偏置总限幅 ±15 mm、5 帧均值、300 ms 稳态 | 稳态等待 500 ms + 10 帧均值（`F_L>80 N && F_R>80 N` 过滤）；每上膛周期只抓 1 次（`latch=2` 复位）；条件 `lastAppliedTargetN>0` 且 `|pitch_pos - lastAppliedPitch|<=2 mm`；`err=target-F_actual`；死区 1.5 N；`delta=Clamp(-0.7*err*3.0, ±15) mm`；`bias=Clamp(bias+delta, ±40) mm`；localStorage；自动更新开关（默认开）+ 清零按钮；只更新偏置不动机构 | **采纳 B**。死区 1.5 N 大于 1.03 N 量化步进；阻尼 0.7 防过调；500 ms+10 帧更稳；±15 单步 / ±40 总限幅。A 的 0.5 N 死区、±15 总限幅不采纳 |
| 7 | UI 门控/交互 | 8 项第 4 项改 `latch_state===2`；停写 0；保留映射编辑/采数 | 同 A；停止写 `48=-100`；状态徽章 `未启用/空载定位中/已到位（待上膛校验）/触及软限位/已上膛·校验通过/已上膛·建议复调`；常驻提示三步操作 | **采纳 B**；补充：参数页 48 名称/单位变为 `kTensionPitchTargetMm`（mm）、49/50 消失，UI 不再读 `params[49]/params[50]`，容差固定 1.5 N 显示、R2R 柔度用本地可调常量 |
| 8 | 验收范围 | 含写参白名单台架（Latched 写有效 48 被拒、写 -100 放行）、上膛后不动 pitch、方向验证、逐发采数 | 4.3 五步（退膛定位/中断防自启/软限位/上膛校验与 R2R 收敛/实打采数） | **合并采纳**：B 五步 + A 的写参白名单与「上膛后不被驱动」核对 + 逐发采数归档 |

一致项：不改遥测帧/协议布局/安全/发射/模式/流程/视觉/RS485 驱动；不自动动上膛/退膛机构；上膛后绝不驱动 pitch；构建须强删旧 `app_main.cpp.obj` 防 `sizeof(DartLauncher)` 变化踩 bss。

## 三、定稿设计

### 3.1 参数与白名单（`dart_params.hpp`、`tunable_params.{hpp,cpp}`）

- `ParamId`：`TensionTargetN=48` 改名/重定义为 **`TensionPitchTargetMm = 48`**；从枚举、`RuntimeParams`、`ReadField/WriteField`、`kParamTable` 移除 `TensionAimToleranceN(49)`、`TensionPitchGain(50)`。注释：`47` 预留 5p；`48` 用于 5s（`5q/5r` 的 49/50 已移除）。参数表 41→39 项，`ComputeSchemaHash()` 自动变化（DartStudio 收到 schema 变化重拉参数表）。
- `kParamTable`：`{ParamId::TensionPitchTargetMm, "kTensionPitchTargetMm", -100.0f, 120.0f, -100.0f, true}`。
- `RuntimeParams`：`double tension_pitch_target_mm = -100.0;`（替换 `tension_target_n/tension_aim_tolerance_n/tension_pitch_gain`）。
- `dart_params.hpp` 常量：保留 `kTensionPitchSpeed=0.010`、`kTensionAimStableMs=100`、`kTensionAimTotalTimeoutMs=25000`，新增 `kTensionPitchDisableMm=-100.0`、`kTensionPitchDisableThresholdMm=-99.0`；删除 5r 不再使用的 `kTensionTrackLeadM/kTensionTrackSpeedPerN/kTensionTrackMinSpeed/kTensionTrackEmaAlpha/kTensionConfirmDelayMs/kTensionConfirmFrames/kTensionSampleTimeoutMs/kTensionAimSettleTimeoutMs/kTensionMaxRefines/kTensionAimFreshMs` 等（保留 `kTensionLeftZeroRaw/kTensionRightZeroRaw/kTensionNPerRaw` 供遥测/力显示）。`MotorAxis::TrackRamp` 保留不删（不强制回退 `motor_axis`）。
- `IsTensionParam(id)`：仅 `TensionPitchTargetMm`。
- `CanWriteTensionParam(gate, value)`：先 `BaseWriteAllowed(gate)`；`value > -99.0` 还要求 `mode==Manual && group==Aim && latch_state==Released`；`value <= -99.0`（停止）只需 `BaseWriteAllowed`（`Latched`/`Slider`/`Powerless` 下也放行）。
- 写入 48（含停止值）递增 `staging_tension_seq_`；`pending_tension_only_`、`CommitSwap`（`BaseWriteAllowed`）、`ResetAll`（`CanWriteParams`）逻辑沿用 5r；普通参数在 `Latched` 仍拒。
- 武装：`TensionArmOnSeqChange(armed, applied_seq, new_seq, target_mm)`：`armed = (target_mm > kTensionPitchDisableThresholdMm)`；`TensionArmAllow` 门控不满足立即清武装。

### 3.2 固件纯逻辑 `tension_aim.{hpp,cpp}`（重写）

- `enum class TensionAimState : uint8_t { Disabled, Moving, Hold }`；`enum class TensionAimEvent : uint8_t { None, Reached, LimitHit, Stopped }`（去掉 `SensorStale`）。
- `TensionGateInput`：`pitch_installed/pitch_homed/pitch_homing/mode/group/pitch_rate/latch_state/sequence_busy/slider_must_hold/fault/estop/match_override/leave_manual/remote_online/target_mm`；`TensionGateOk` 全部为真（锁止 `LatchState::Released`，`target_mm > -99`）。
- `TensionAimInput`：`now_ms/allow/target_mm/pitch_settled/pitch_pos/pitch_min/pitch_max`。
- `TensionAimOutput`：`start_ramp/target_m/stop_hold/state/event`。
- `Update()`：
  1. `!allow || target_mm <= kTensionPitchDisableThresholdMm` → `Reset()` 返回 `Disabled`。
  2. `Disabled → Moving`：`raw_m = target_mm * 0.001`；`clamped_m = Clamp(raw_m, pitch_min, pitch_max)`；`limit_clamped_ = (raw_m < pitch_min - 1e-6) || (raw_m > pitch_max + 1e-6)`；记录 `run_start_ms_=now`、`stable_ms_=0`、`settled_prev_=false`；输出 `start_ramp=true, target_m=clamped_m`（调用方执行一次 `pitch_.Axis().RampTo(clamped_m, kTensionPitchSpeed)`）。
  3. `Moving`：`pitch_settled` 连续保持满 `kTensionAimStableMs=100 ms` → 进 `Hold`，`event = limit_clamped_ ? LimitHit : Reached`；`now - run_start_ms_ >= 25000` → `stop_hold=true`、`Stopped`、进 `Hold`。
  4. `Hold`：不再输出，直到 Reset。
- 删除 5r 的 EMA/采样/Confirm/补调/测力失效逻辑；零 LibXR/HAL/FreeRTOS 依赖。

### 3.3 适配层 `hw/launcher_hw.{hpp,cpp}`

- `TensionGateInput` 填 `latch_state`（Released 才过）与 `target_mm`；`commit` 后 `TensionArmOnSeqChange(..., tension_pitch_target_mm)`；其余 5r 的 `applied_tension_seq_`/`prev_tension_allow_` 逻辑保留。
- `UpdateTensionAim()`：`out.start_ramp` → `pitch_.Axis().RampTo(out.target_m, kTensionPitchSpeed)`；`(out.stop_hold || falling) && command_.pitch_rate == 0.0 && Homed && !Homing` → `pitch_.Axis().HoldPosition()`；`falling` → `tension_aim_.Reset()`；不再读/算力 EMA（力遥测仍在其它路径上报）。
- 日志：`预紧到位 pi=%.1fmm(目标%.1f)`、`预紧触限 pi=%.1fmm(请求%.1f)`、`预紧定位超时 pi=%.1fmm`（均 ≤64 B，边沿触发）。
- 不改遥测/协议/安全/流程/模式；`HostPort::CommitParams` 沿用 5r 透出 `tension_seq`（如无改动可不动）。

### 3.4 DartStudio `tools/dart_studio/web/index.html`（`style.css` 按需）

- 参数 48 语义改为目标 pitch 位置 mm；`param_set 48 = pitchCmdMm`；停止写 `48 = -100`；不再读 `params[49]/[50]`；容差常量 1.5 N、R2R 柔度默认 3.0 mm/N（面板可调本地）。
- 映射：`tensionForceForDistance(distance)` 沿用原表（15-25 m 滑条/外推斜率）；`tensionPitchForForce(force)` 用表内有效 `pitch_mm` 点按 force 排序分段线性插值，超出按 `-3.0 mm/N` 外推，不足 2 点用单点或默认 `89.6 - (F-164.8)*3.0`；`pitch_cmd_mm = pitch_base_mm + r2r_bias_mm`，预览显示 `目标力 X N → 基础 Y mm + R2R偏置 Z mm = 下发 48=W mm`，超 `[-75, 95]` 显示软限位提示（15 m 预计触限）。直输力模式同理。
- R2R（`localStorage`，如 `dartstudio.tensionR2r.v1`）：监听 `TelemetryFast`：`latch_state===1 && (safety_flags&32)===0 && (safety_flags&1)===0 && fault===0` 且本上膛周期未采样：稳态等 500 ms → 连续采 10 帧 `F_L>80 && F_R>80` 的 `0.5*(F_L+F_R)` 取均值 `F_actual` 与当前 `pitch_pos_mm` → 置本周期已采样（`latch_state===2` 时复位）。仅当 `lastAppliedTargetN>0` 且 `|pitch_pos_mm - lastAppliedPitchMm| <= 2.0 mm` 时：`err = target - F_actual`；`|err|<=1.5` 显示「上膛校验通过」；否则 `delta=Clamp(-0.7*err*compliance, -15, 15)`，`bias=Clamp(bias+delta, -40, 40)` 并保存；显示 `实测 F_actual（差 ΔF），R2R 偏置已更新为 Z mm；本发要重调请手动退膛后再点应用，否则下一发自动补偿`。提供自动更新开关（默认开；关时仅显示建议值 +「采纳修正」按钮）、柔度输入（默认 3.0）、「清零 R2R 偏置」按钮；绝不自动动上膛/退膛/pitch。
- 门控 8 项：`手动模式`、`瞄准组（左拨杆上）`、`pitch 摇杆回中 |rc_right_y|<=0.05`、**`已退膛且已放开 latch_state===2`**、`pitch 已回零`、`无故障/无急停/非比赛占用`、`流程空闲`、`滑块未托持`；`applyTensionTarget()` 入口复查；不满足只 log 警告不下发；停止按钮始终可点。
- 状态徽章：`未启用 / 空载定位中 / 已到位（待上膛校验）/ 触及软限位 / 已上膛·校验通过 / 已上膛·建议复调`（pitch 在走→空载定位中；静止且未上膛→已到位；在软限位→触及软限位；上膛后按 R2R 结果）。常驻提示：退膛松弦（latch=2）+ 手动 Aim 组 + 摇杆回中 → 应用目标空载走 pitch → 上膛自动校验并更新 R2R 偏置；切组/上膛/推摇杆立即刹停且切回不自启；停止写 48=-100 始终可点。
- 保留 BIAO 面板/`vision.js`/5q 映射表/采数辅助/本机与小电脑本地桥接页改动；`tensionCurrentTarget` 等改为记录 UI 目标力与下发 48(mm)。

### 3.5 允许改的文件

- 固件模块：`src/dart_params.hpp`、`src/tunable_params.{hpp,cpp}`、`src/tension_aim.{hpp,cpp}`、`src/hw/launcher_hw.{hpp,cpp}`、`test/host_test.cpp`、`README.md`。
- DartStudio：`tools/dart_studio/web/index.html`（`web/style.css` 按需）。
- 文档/计划：`handoff.md`（阶段 5 主对话/worker 更新）、`plans/tasks/5s-*`。
- **严禁改**：`safety.*`、`launch_sequence.*`、`match_flow.*`、`mode_logic.*`、`host_protocol.*`、`vision_aim.*`、`tension_port.*`、`motor_axis.*`（`TrackRamp` 可保留不动）、`host_port.*`（除非必须，不改更佳）、`server.py/protocol.py/transport.py/scope.js/twin.py`、`xrobot.lock`、YAML、`User/xrobot_main.hpp`；不改 103 B `TelemetryFast`/其它遥测布局；严禁运行 `xrobot setup/gen`。

## 四、阶段划分

1. **阶段 1（纯逻辑）**：`dart_params.hpp` 常量、`tunable_params.{hpp,cpp}` 参数/白名单、`tension_aim.{hpp,cpp}` 重写。
2. **阶段 2（适配层+主机测试）**：`launcher_hw`、`test/host_test.cpp` 更新 `TestFiveQ/TestFiveR` 并加 `TestFiveS`；跑 host_test、hx711、纯逻辑依赖检查。
3. **阶段 3（固件构建）**：删旧 `app_main.cpp.obj` 及改动模块 obj；`cmake --build --preset debug -j 1` 零错零模块 warning；记 RAM/FLASH/ELF/BIN SHA-256。
4. **阶段 4（DartStudio）**：改 `web/index.html`（按需 `style.css`）；`node --check`；`python -m unittest test_protocol test_sessions` 13 OK；headless 验门控/预览/R2R 显示不裁切。
5. **阶段 5（审查+推送+同步）**：reviewer 独立复核或主对话独立复核（APPROVED）；推 `li718peizhe/feibiao` main（不 force）；同步小电脑（保留本地 6 修改文件与 telemetry/records，Chrome F5 刷新）；本机源同步；更新 `handoff.md` 并推送同步。
6. **阶段 6（用户台架）**：烧 5s BIN（1000 kHz `reset halt` 序列，退膛/无镖/解除储能/手离机构/前方无人）→ 台架验收 → 逐发采数。

## 五、验证与验收标准

### 5.1 主机测试
1. 参数：48 名称 `kTensionPitchTargetMm`、范围 `[-100,120]`、默认 `-100`、夹紧；49/50 返回 `UnknownParam`；SchemaHash 随表变化。
2. 写参白名单：`Released+Manual+Aim` 写 `48=50.5`、`48=0.0`（合法位置）均 `Ok`、`CommitSwap` 成功、`ActiveTensionSeq()` 递增且武装；`Latched/Unknown/Slider/非 Aim` 写 `48=50.5` → `ForbiddenState`；`Latched/Slider/Powerless` 写 `48=-100` → `Ok` 可提交且武装清零；普通参数 `Latched` 仍拒；`ResetAll` 仍拒；`pending_tension_only_` 行为不变。
3. 门控与武装：`latch==Released` 才允许；门控任一项失效清武装；切回 Aim 不自启；新写 48 才重新武装；下降沿 `HoldPosition()+Reset()`（`pitch_rate!=0` 不覆盖摇杆）。
4. 定位：`Moving` 只输出一次 `start_ramp`，`target_m = Clamp(48mm, min, max)`；`pitch_settled` 连续 100 ms → `Reached/Hold`；请求 +100 → 夹到 +95、`LimitHit`；请求 -80 → 夹到 -75、`LimitHit`；25 s 未稳 → `Stopped/Hold`；`!allow` 或写停止 → Reset。
5. 规范：`host_test` PASS（记录新 checks）、`hx711_port_test` PASS 2193、纯逻辑依赖检查零输出、src 无新增宏/vector/function/异常/RTTI、日志 ≤64 B。

### 5.2 固件与 DartStudio
- 构建零错零模块 warning、obj 实打实重编、RAM/FLASH/ELF/BIN SHA-256 记录。
- DartStudio `node --check`（内联脚本）通过、13 tests OK；headless 检查门控/映射预览/R2R 卡片/按钮不裁切；GET `/` 含新门控文案与 BIAO 面板。

### 5.3 台架验收（用户，无镖、退膛、手离机构、前方无人）
1. 烧录 5s BIN → 全轴回零 → 退膛 `latch=2`。
2. 滑块组时 UI「已退膛且已放开」绿但「瞄准组」红；写 `48=170`/有效位置应返回 `FORBIDDEN_STATE`（或门控灰置）；切手动 Aim 组摇杆回中，8 项全绿。
3. 应用 `21.4 m`（179.5 N / 50.5 mm）：`48=50.5`，pitch 空载 **连续平滑** 走到 50.5 mm，无顿挫、`fault=0`，串口见 `预紧到位`；中途切组/推摇杆/点停止/写 `-100` → 立即停且切回不自启。
4. 方向：直输 `前值+6 N` 目标 → pitch 变小、力预期变大；`前值−6 N` → pitch 变大。
5. 15.0 m：pitch 平滑停在 +95 mm 并报 `预紧触限`、`fault=0`。
6. 上膛校验与 R2R：切滑块组空上膛 `latch=1` → 门控变红；0.5 s 后自动抓拍双端实测力并显示偏差/更新偏置（`F_L/F_R>80 N` 才采）；若偏差 >±1.5 N，手动退膛 → Aim 组再应用（带偏置修正）→ 再上膛，实测力收敛；重复 2~3 轮验证；上膛后确认 pitch 不再被驱动。
7. 逐发采数：记录目标、基础 pitch、偏置、最终 48(mm)、实测力、落点、横向偏差、皮筋累计发数，落 `records/20261224_tension_loop/` 与 `measurements.csv`；换筋/重标后点「清零 R2R 偏置」。

## 六、风险点与需人工确认

1. **`ParamId 48` 语义从 N 改为 mm**：旧版 5q/5r DartStudio/脚本读 48 为 N 会不对；必须同步更新 DartStudio 并 F5 刷新；历史记录中 5q/5r 的 48=N 与本任务 48=mm 注明区分。参数 49/50 被移除，参数页/文档同步。
2. **上膛后不自动重调**：R2R 只在跨上膛周期生效；四发连发内 pitch 固定；要逐发修正需人工退膛循环（用户已确认不自动动上膛/退膛）。
3. **柔度/阻尼/限幅为初值**（3.0 mm/N、0.7、单步 ±15 mm、总 ±40 mm、死区 1.5 N）：面板可调；换皮筋/重标记得清偏置。
4. **0 mm 合法位置**：停止用 `-100`（`<=-99`）；UI 与参数表必须一致；固件对有效位置内部 clamp 到 `[-75, 95] mm`。
5. **烧录安全**：退膛、不带镖、解除储能、手离机构、前方无人；构建强删旧 `app_main.cpp.obj` 防 bss 踩坏。
6. **需人工确认处**：无阻塞项；可选项：UI 是否要「实测超差后引导退膛并自动重应用」的一键流程（默认不做，仅文字提示 + 手动再点应用），用户未提则按默认。

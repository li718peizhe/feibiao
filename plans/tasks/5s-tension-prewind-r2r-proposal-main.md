# 任务 5s：拉力控制改「退膛空载定位 + 上膛测力校验 / 跨周期偏置」（A 版：主对话）

状态：**提案（A 版）**，待与 planner B 版合稿

## 一、背景与硬约束（2026-12-24 用户确认）

1. 用户指出：拉力调节只有 pitch 单个电机；**上膛后电机拉不动皮筋**，所以 5r「先上膛（Latched）→左拨杆上 Aim 组→应用目标」的力闭环不可行。5r（`f6bbb35` / feibiao `b391830`）尚未烧录，直接作废该控制方向。
2. 退膛/松弦（`latch==Released`）时 pitch 空载可自由、丝滑移动；但此时双端测力只有 15~35 N（2.06 N/raw 量化粗 + 发射机构停靠摩擦），**不能**用来做 160~190 N 的发射预紧力闭环，只适合做断筋/异常判断。
3. 发射预紧力与 pitch 位置有可重复的标定关系（上膛后、发射前双端观测力均值）：

| 距离 | 力（均值） | pitch |
|---|---|---|
| 16.2 m（1.4 m 靶心） | 164.8 N | ≈89.6 mm |
| 21.4 m（地面） | 179.5 N | 50.5 mm |
| 22.39 m（地面） | 185.5 N | 27.7 mm |

局部柔度约 0.33 N/mm（约 3.0 mm/N），但皮筋衰减/换筋会漂移。
4. 用户确认按 planner 建议的 **方案 1 + 切法 3** 做：退膛空载位置定位 + 上膛测力校验与 Run-to-Run 偏置补偿；固件极简（只做位置定位与安全门控），映射/偏置/学习全放 DartStudio，今晚采数不用反复改烧固件。

## 二、总体方案

流程：`退膛（latch=2）→ 手动 Aim 组 → 应用目标（pitch 空载走到目标位置）→ 上膛（latch=1）→ 上位机抓拍实测力校验并更新偏置（不动机构）→ 发射/采数 → 退膛 → 下次应用自动带上偏置`。

- **固件（极简）**：把 5r 的力闭环状态机去掉，改为「目标 pitch 位置」位置定位；门控从 `Latched` 改回 `Released`；保留 5r 的 48..50 写参白名单/单次武装/门控下降沿刹停/切组不自启。
- **DartStudio**：持有距离→力→pitch 的映射表（已有 `pitch_mm` 列）与 R2R 偏置；应用时写「目标 pitch 位置」+「目标拉力」两个参数；上膛后自动抓稳态实测力算偏差、更新偏置并展示；绝不自动上膛/退膛/动 pitch。

## 三、设计细节

### 3.1 参数（`ParamId`）

- `48 kTensionTargetN`：目标拉力 N，`0..230`，默认 0；**0 = 关闭/停止；>0 = 启用并触发一次定位**。保留现有语义，仅作启用/停止、触发序号与 UI/日志目标。
- `49 kTensionAimToleranceN`：`0.5..10`，默认 1.5；**固件不再用于闭环**，保留供上位机判断「上膛实测力偏差是否到位」。
- `50 kTensionPitchGain`：`0..0.010`，默认 0.0025；保留兼容（固件不再用于控制，上位机可用映射表/内部柔度，不依赖它）。
- **新增 `51 kTensionPitchTargetM`**：目标 pitch 位置（m），范围取 pitch 软限位 `kPitchBottom..kPitchTopLimit`（−0.075..0.095 m），clamp_on_oob=true，默认 `0.0896`（16.2 m 标定位置）。`IsTensionParam` 加入 51；`RuntimeParams` 增 `tension_pitch_target_m = 0.0896`；`ReadField/WriteField/kParamTable` 同步；参数总数 41→42，`SchemaHash` 变化。
- 写参白名单（`CanWriteTensionParam`）：`BaseWriteAllowed` 不变；`48>0` 必须 `Manual + Aim + latch==Released`（由 5r 的 Latched 改回 Released）；`48<=0`、49、50、**51** 只需 `BaseWriteAllowed`。
- 序号：仍只在写 `48` 时递增 `staging_tension_seq_`；写 51 不触发武装/移动（避免只写位置就跑），再由写 48 触发。

### 3.2 固件控制：位置定位（`TensionAim` 简化重写）

- 门控 `TensionGateOk`：`pitch_installed && pitch_homed && !pitch_homing && mode==Manual && group==Aim && pitch_rate==0 && latch_state==Released && !sequence_busy && !slider_must_hold && fault==None && !estop && !match_override && !leave_manual && remote_online && target_n>0`（去掉对 `gain>0` 的依赖；锁止条件改 Released）。
- 单次武装保留：`TensionArmOnSeqChange` / `TensionArmAllow` 逻辑不变；门控不满足立即清武装，切回 Aim 组不自启，必须重新写 48。
- 状态机（纯逻辑 `TensionAim`）：
  - `Disabled → Moving → Hold`。
  - `Moving` 进入时（`allow` 首次为真或 48 新序号后 Reset 再允许）：`desired = Clamp(tension_pitch_target_m, pitch_min, pitch_max)`，输出一次 `set_target=true + target_m=desired`，调用方执行 `pitch_.Axis().RampTo(desired, kTensionPitchSpeed)`（10 mm/s，匀速连续平滑，无顿挫）。
  - 若 `|desired - tension_pitch_target_m| > kPitchTolerance` 记 `clamped_=true`。
  - 之后每拍：`pitch_settled` → `event = clamped_ ? LimitHit : Reached`，`stop_hold=true` → `Hold`；总超时 `kTensionAimTotalTimeoutMs=25 s` 未到位 → `Stopped` → `Hold`；`!allow || target_n<=0` → `Reset()`。
  - `Hold` 不发运动指令，pitch 由 `MotorAxis` 位置保持；不追蠕变，需新写 48/门控下降沿/参数版本变化才 Reset。
- 门控下降沿：与原 5r 相同，`pitch_rate==0` 时 `HoldPosition()` + `Reset()`（推摇杆不覆盖手动点动）。上膛/切组/推摇杆/点停止都立即刹停且切回不自启。
- 不再需要：EMA/采样帧/Confirm 停稳延时/补调/测力失效判定；`dart_params.hpp` 删掉 5r 的 `kTensionTrackSpeedPerN/kTensionTrackMinSpeed/kTensionTrackEmaAlpha/kTensionConfirmDelayMs/kTensionConfirmFrames/kTensionSampleTimeoutMs/kTensionMaxRefines` 等不再使用常量（`TrackRamp` 可保留不动，不强制回退 `motor_axis`）。
- 日志（≤64 B，边沿触发）：
  - `拉力预紧到位 %.1fmm 目标%.1fN`（Reached）
  - `拉力预紧触限 %.1fmm 目标%.1fN`（LimitHit）
  - `拉力预紧停止 %.1fmm`（Stopped）
  - `拉力预紧剩余 %d` 不需要；`48=0`/切组刹停沿用原有 `Reset` 日志可省或保留 1 行。
- 遥测/协议布局不变；不改 `Safety/LaunchSequence/MatchFlow/ModeLogic/HostProtocol/VisionAim/TensionPort`。

### 3.3 DartStudio

1. **映射（映射表已有 `pitch_mm` 列）**：
   - `tensionPitchForDistance(distance)`：用有效 `pitch_mm` 行按 distance 分段线性插值；超出范围用端部斜率外推（无 pitch 数据的行过滤）。
   - 直输力模式：按 `(force, pitch_mm)` 排序分段线性插值；退化时用 `89.6 - (F-164.8)*3.0` mm。
   - 计算值 clamp 到 `[-75, 95] mm`；若插值/外推超出则提示「预计超出软限位」。
   - 应用时先写 `param_set 51 = pitch_m/1000`，再写 `param_set 48 = 目标拉力N`（保证固件武装时 51 已就绪）。
2. **R2R 偏置（Run-to-Run）**：
   - `tensionR2rBiasMm` 存 `localStorage`（key `dartstudio.tensionR2rBias.v1`），UI 显示当前偏置与「清零偏置」按钮。
   - 抓拍：`tensionAppliedTargetN>0` 且最近一次写入的 48>0；遥测 `latch_state===1` 且流程空闲、无故障，持续稳定 ≥300 ms 后，取最近约 5 帧（0.1 s）双端观测力均值作上膛实测 `F_actual`；每次 `latch=1` 周期只抓拍一次（latch 掉回 Released 后重新武装抓拍）。
   - 偏差 `e = targetN - F_actual`；`|e| ≤ 0.5 N` 不更新（死区）；否则 `biasMm += -e / 0.33`（实测低于目标 → 负偏置 → pitch 往小调以加力；限制 `biasMm ∈ [-15, +15] mm`）。
   - 显示：`上膛实测 X.X N，偏差 ±Y.Y N，偏置已更新 Z mm（下次退膛应用生效）`；不自动改 48、不自动退膛/上膛/动 pitch。
   - 应用时 `pitchCmdMm = clamp(basePitchMm + biasMm, -75, 95)`；UI 实时显示 `目标拉力 / 基准 pitch / 偏置 / 最终 pitch / 48 / 51`。
   - 偏置与当前映射/皮筋套次绑定；提供清零（换筋/重标时用）。
3. **门控 8 项**：`手动模式`、`瞄准组（左拨杆上）`、`pitch 摇杆回中 |rc_right_y|<=0.05`、**`已退膛松弦 latch_state===2`**（替换原已上膛锁止）、`pitch 已回零`、`无故障/无急停/非比赛占用`、`流程空闲`、`滑块未托持`。`applyTensionTarget()` 入口复查；不满足只 log 警告不下发。停止按钮（写 48=0）始终可点。
4. **状态徽章**：未启用 / 等待退膛 / 定位中（pitch 在走）/ 定位到位 / 触及软限位 / 已上膛·实测校验（显示实测与偏差）/ 测力失效。常驻提示改为：先退膛松弦（latch=2）→ 手动 Aim 组、摇杆回中 → 点「应用目标」空载走到目标位置 → 再上膛读实测力（上位机自动记偏置，下次退膛应用生效）；上膛后不再动 pitch；切组/推摇杆/停止立即停且切回不自启。
5. 保留距离滑条/直输/映射表编辑/采数辅助；`style.css` 按需（尽量不改）。

### 3.4 文件清单

- 固件模块 `dart-fw/Modules/local/DartLauncher`：`src/dart_params.hpp`、`src/tunable_params.{hpp,cpp}`、`src/tension_aim.{hpp,cpp}`、`src/hw/launcher_hw.{hpp,cpp}`、`test/host_test.cpp`、`README.md`（`src/motor_axis.*`/`host_port.*` 可不动）。
- DartStudio：`tools/dart_studio/web/index.html`（`style.css` 按需）。
- 禁止改：`safety.*`、`launch_sequence.*`、`match_flow.*`、`mode_logic.*`、`host_protocol.*`、`vision_aim.*`、`tension_port.*`、`server.py/protocol.py/transport.py/scope.js/twin.py`、YAML、`xrobot.lock`；不改遥测帧布局、不跑 `xrobot setup/gen`。

## 四、验证与验收

### 4.1 主机测试（更新 `TestFiveR` / 新增 `TestFiveS`）
- 参数 48..51 默认/夹紧/SchemaHash；51 范围 −0.075..0.095。
- 白名单：`Manual+Aim+Released` 写 48>0 Ok 且提交 seq 递增；`Latched`/`Slider`/`Released+非 Aim` 写非零 48 拒 `ForbiddenState`；普通参数 `Latched` 仍拒；`48=0`、49、50、51 基础门控可写；写 51 不改 seq、不武装；`ResetAll` 仍拒。
- 门控与单次武装：`latch==Released` 才允许；切组/推摇杆/上膛/流程忙/滑块托持/故障/急停/比赛占用/离线/clamp 全部门控失效清武装；切回不自启；新 48 才重新武装；下降沿 `HoldPosition()+Reset()`。
- 定位：`RampTo(Clamp(51,min,max), 10 mm/s)` 一次下发；到位 `Reached`；51 超软限位 `LimitHit`；25 s 未到位 `Stopped`；`!allow` Reset；修改 51 后重新写 48 会到新位置。
- `host_test` PASS（记录新 checks 数）、`hx711_port_test` PASS 2193、纯逻辑依赖检查零输出。

### 4.2 固件与 DartStudio
- 删旧 `app_main.cpp.obj`（及 launcher_hw/tunable_params/tension_aim/motor_axis 等 obj）后 `cmake --build --preset debug -j 1` 零错零模块 warning；记录 RAM/FLASH/ELF/BIN SHA-256。
- DartStudio：`node --check` 内联脚本；`python -m unittest test_protocol test_sessions` 13 OK；headless 检查门控文案/R2R 显示不裁切。

### 4.3 台架验收（用户，无镖/退膛/手离机构/前方无人）
1. 烧录 5s BIN（1000 kHz `reset halt` 序列）→ 全轴回零 → 退膛 `latch=2`。
2. 滑块组时 UI「已退膛松弦」绿但「瞄准组」红；写 `48=170` 返回 `FORBIDDEN_STATE`（或直接参数页验证）；切到手动 Aim 组摇杆回中，门控全绿。
3. 应用 16.2 m（164.8 N）：`51=0.0896`、`48=164.8`，pitch 空载连续平滑走到 89.6 mm，无顿挫、`fault=0`，日志「拉力预紧到位」；中途切组/推摇杆/点停止/写 48=0 → 立即停且切回不自启。
4. 上膛（滑块组空上膛 `latch=1`）→ 遥测双端实测力约 165 N；UI 自动抓拍并显示偏差/更新偏置（首次预期 ±2~5 N）。退膛 → 再点应用：pitch 位置按偏置自动修正；再上膛 → 实测力更接近目标（≤±1.5 N 左右）。重复 2~3 轮验证收敛。
5. 直输 165±6 N 两方向：pitch 位置对应变化（约 ±18 mm），方向正确（目标加大→pitch 变小→力增大）。
6. 15.0 m：预计 pitch >95 mm，固件 clamp 到 95 mm 并报 `拉力预紧触限`/UI 提示；`fault=0`。
7. 上膛后确认 pitch 不再被驱动（不写新 48）；切组/退膛后切回 Aim 不自启。
8. 逐发采数：每发记录目标、偏置、最终 pitch、上膛实测力、落点、横向偏差、皮筋累计发数；落 `records/20261224_tension_loop/` 并更新 `measurements.csv`。

## 五、风险与待确认

1. R2R 只能在「退膛→应用→上膛」周期修正；上膛后不能自动重调（用户已明确不自动动上膛/退膛）。四发连发期间 pitch 固定在应用前的值，发间不调；需要逐发修正时按人工单发循环。
2. 柔度 0.33 N/mm 是区域近似；映射表默认 3 点（89.6/50.5/27.7）可编辑，R2R 逐步学习，偏差大时一轮收敛、必要时两轮。
3. 复用了 51 参数；若固件只收到 48 未写 51，会去默认 89.6 mm——UI 必须先写 51 再写 48；参数页手写需注意。
4. 皮筋衰减/换筋后旧偏置可能不对，提供清零；偏置限幅 ±15 mm。
5. 5r 的 `TrackRamp` 等代码保留不再使用也不影响；5s BIN 取代板上 5q 镜像；烧录前退膛/无镖/手离机构/前方无人。

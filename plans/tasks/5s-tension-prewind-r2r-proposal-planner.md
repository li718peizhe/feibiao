# 任务 5s 实施方案（B 版 / 独立 Planner）：退膛空载定位 + 上膛测力校验 / 跨周期自学习偏置（R2R）

- **日期**：2026-12-24
- **范围**：仅规划文档；不改代码、不编译、不烧录、不 push。
- **基线**：在 5r（`f6bbb35` / `feibiao main b391830`）基础上修改；当前板载仍为 5q（5r 未烧录即作废）。
- **核心前提**：`pitch` 预紧丝杠仅单电机驱动，上膛锁止后皮筋张力（~160–190 N/端）导致电机拉不动，只能在**退膛松弦态（`latch_state == Released`）**空载移动 `pitch`；而发射预紧力只在**上膛锁止态（`latch_state == Latched`）**才可准确观测。因此将系统拆分为：**固件极简空载位置定位 + DartStudio 映射与跨周期自学习（Run-to-Run）偏置补偿**。

---

## 1. 参数与协议设计

### 1.1 参数选择：复用重构 `ParamId 48`，移除无用固件力闭环参数 `49/50`
- **关键坑点**：`pitch` 有效物理行程为 `[-75.0, +95.0] mm`，**`0.0 mm` 是合法物理位置**，不能像 5q/5r 的拉力目标那样把 `0` 作为“停止/关闭”哨兵值。
- **B 版建议**：不额外占用 `ParamId 51`，直接将 `ParamId 48` 重定义为目标 `pitch` 位置（mm），并移除固件侧不再使用的 `49`（力容差）和 `50`（力增益），释放 `49..` 槽位且避免「在线调参」页出现两个无效死参数：
  - `ParamId::TensionPitchTargetMm = 48`（名称 `"kTensionPitchTargetMm"`）
  - **单位**：`mm`（与日志、UI、`pitch` 标定表一致）
  - **范围与默认值**：`min_val = -100.0f`，`max_val = 120.0f`，`default_val = -100.0f`，`clamp_on_oob = true`
  - **启用 / 停止语义**：
    - `value <= -99.0f`（约定停止值为 `-100.0f`）：**关闭 / 停止定位**（解除武装并刹停）；
    - `value > -99.0f`：**有效位置请求**。固件内部换算为 `m` 后与 `[pitch_min, pitch_max]`（`[-75.0, +95.0] mm`）夹紧；允许前端传入略超软限位的估算值（如 15 m 对应 `+100 mm`），固件会平滑走到软限位 `+95.0 mm` 停稳并打 `LimitHit` 提示日志（不报故障）。
- **协议与 `SchemaHash` 影响**：
  - 零新增二进制帧类型、零改动 103 B `TelemetryFast` 布局；完全复用现有 `PARAM_SET (0x22)` / `PARAM_ACK (0x23)`。
  - 参数表由 41 项精简为 39 项，`ComputeSchemaHash()` 自动变化；DartStudio 收到 `HELLO_ACK` 检测到 `schema_changed` 会自动重拉 `PARAM_LIST`，零兼容问题。
- **写参白名单与单次武装**：
  - 保持通用 `CanWriteParams(gate)` 完全不变（普通 PID/视觉参数在 `Latched` 时仍禁止写入）。
  - `ParamId 48` 专用写参规则 `CanWriteTensionParam(gate, value)`：
    - **停止命令（`value <= -99.0f`）**：仅需 `BaseWriteAllowed(gate)`（无故障、无急停/比赛占用、非忙/回零/上膛/退膛/滑块托持、无力或手动模式），**在 `Latched`、`Slider` 组、`Powerless` 下均放行**，保证红色「停止」按钮随时有效且可 `CommitSwap`；
    - **有效目标（`value > -99.0f`）**：要求 `BaseWriteAllowed(gate) && gate.mode == Mode::Manual && gate.group == ManualGroup::Aim && gate.latch_state == LatchState::Released`，从源头拒绝非 Aim 组或已上膛/未知态下的非零写入。
  - **单次武装**：沿用 5r 的 `staging_tension_seq_` / `active_tension_seq_` 与 `TensionArmOnSeqChange()`；仅写入 `ParamId 48` 时递增 `seq`，提交后若 `value > -99.0f` 则武装，若 `value <= -99.0f` 则清武装。
- **`host_test.cpp` 影响**：更新 `TestFiveQ` / `TestFiveR` 中对 `48..50` 的断言为 `48` 新定义与退膛写参门控，并新增 `TestFiveS` 覆盖位置定位全边界。

---

## 2. 固件状态机与门控（极简纯逻辑）

### 2.1 状态机设计（`src/tension_aim.{hpp,cpp}`，零 LibXR/HAL/FreeRTOS 依赖）
- **状态枚举**：`enum class TensionAimState : std::uint8_t { Disabled, Moving, Hold };`
- **边沿事件**：`enum class TensionAimEvent : std::uint8_t { None, Reached, LimitHit, Stopped };`（不再依赖 RS485，去掉 `SensorStale`）。
- **输入 / 输出结构体**：
  - `TensionAimInput`：`now_ms`、`allow`、`target_mm`、`pitch_settled`、`pitch_pos`、`pitch_min`、`pitch_max`。
  - `TensionAimOutput`：`start_ramp`（为真时调用方执行一次 `pitch_.Axis().RampTo(target_m, kTensionPitchSpeed)`）、`target_m`、`stop_hold`、`state`、`event`。
- **迁移逻辑**：
  1. `!in.allow || in.target_mm <= kTensionPitchDisableThresholdMm`（`-99.0`）→ `Reset()`，返回 `Disabled`。
  2. `Disabled → Moving`：
     - `raw_m = in.target_mm * 0.001`；
     - `clamped_m = Clamp(raw_m, in.pitch_min, in.pitch_max)`；
     - `limit_clamped_ = (raw_m < in.pitch_min - 1e-6) || (raw_m > in.pitch_max + 1e-6)`；
     - 记录 `run_start_ms_ = now`，输出 `start_ramp = true, target_m = clamped_m`（一次 `RampTo`，1 kHz 位置环以 `10 mm/s` 连续平滑走完全程，**零顿挫**）。
  3. `Moving`：
     - 若 `in.pitch_settled` 连续保持满 `kTensionAimStableMs`（`100 ms`）→ 进入 `Hold`，发 `limit_clamped_ ? Event::LimitHit : Event::Reached`；
     - 若 `now - run_start_ms_ >= kTensionAimTotalTimeoutMs`（`25000 ms`，覆盖 170 mm 全程 17 s + 8 s 余量）→ 输出 `stop_hold = true`，发 `Event::Stopped`，进 `Hold`。
  4. `Hold`：完全静止，不发新指令，直到 `Reset()`。

### 2.2 全部门控与边沿刹停（`src/hw/launcher_hw.cpp`）
- **`TensionGateOk()`（全部为真）**：
  1. `kPitchInstalled && pitch_.Axis().Homed() && !Homing(pitch_.Axis())`
  2. `command_.mode == Mode::Manual && command_.group == ManualGroup::Aim && command_.pitch_rate == 0.0`
  3. `state_.latch_state == LatchState::Released`（**退膛松弦态**）
  4. `!sequence_.Busy() && !Safety::SliderMustHold(state_)`
  5. `state_.fault == SafetyFault::None && !command_.estop && !command_.match_override && !command_.leave_manual && state_.remote_online`
  6. `active_params_.tension_pitch_target_mm > kTensionPitchDisableThresholdMm`
- **切组 / 上膛 / 停止 / 故障瞬间刹停**：
  - `TensionArmAllow(tension_armed_, gate_ok)`：`gate_ok` 一旦变假立刻 `tension_armed_ = false`（切回 Aim 组绝不自启动）。
  - `falling = prev_tension_allow_ && !allow`；当 `(out.stop_hold || falling) && command_.pitch_rate == 0.0 && pitch_.Axis().Homed() && !Homing(pitch_.Axis())` 时，立即调用 `pitch_.Axis().HoldPosition()`，随后 `if (falling) { tension_aim_.Reset(); }`。
  - 推右手 Y 摇杆时 `command_.pitch_rate != 0` 直接让 `Manual()` 接管，不覆盖摇杆输入。
- **稀疏边沿日志（严格 ≤64 B）**：
  - `Reached`：`XR_LOG_INFO("预紧到位 pi=%.1fmm(目标%.1f)", pitch_mm, target_mm);`
  - `LimitHit`：`XR_LOG_WARN("预紧触限 pi=%.1fmm(请求%.1f)", pitch_mm, target_mm);`
  - `Stopped`：`XR_LOG_WARN("预紧定位超时 pi=%.1fmm", pitch_mm);`
- **安全红线**：不产生任何 `SafetyFault`，不修改 `safety.*`、`launch_sequence.*`、`match_flow.*`、`mode_logic.*`、`host_protocol.*`、`vision_aim.*`、`tension_port.*`。

---

## 3. DartStudio 前端设计（`web/index.html` + 少量 `web/style.css`）

不改动 `protocol.py`、`server.py` 与遥测格式，全部逻辑在浏览器端实现并持久化到 `localStorage`。

### 3.1 距离 / 直输力 → 目标 `pitch_mm` 映射
- 沿用可编辑映射表（默认 3 点均含实测 `pitch_mm`）：
  - `(16.2 m, 164.8 N, 89.6 mm, "1.4m靶心实测")`
  - `(21.4 m, 179.5 N, 50.5 mm, "地面实测")`
  - `(22.39 m, 185.5 N, 27.7 mm, "地面实测")`
- **换算规则**：
  - **距离滑条模式（15.0–25.0 m，步进 0.1 m）**：
    1. 先按 `distance → force` 分段线性插值/外推得期望上膛力 `F_target`（与 5q/5r 一致）；
    2. 再用带有效 `pitch_mm` 的映射点按 `force → pitch_mm` 分段线性插值计算基础位置 `pitch_base_mm`（超出首尾点时按默认柔度 `-3.0 mm/N` 外推；若映射表不足 2 个有效 `pitch_mm` 点，退化为单点参考 + `-3.0 mm/N`）。
  - **直输目标拉力模式（N）**：直接用上述 `force → pitch_mm` 规则算 `pitch_base_mm`。
  - **最终下发目标**：`pitch_cmd_mm = pitch_base_mm + r2r_bias_mm`。预览区明确拆解显示：`目标力 179.5 N → 基础 50.5 mm + R2R偏置 -2.1 mm = 下发 48.4 mm`；若 `pitch_cmd_mm > 95.0` 或 `< -75.0` 显示橙色软限位提示（如 15 m 不可达提示）。

### 3.2 跨周期自学习（R2R）偏置算法
- **绝不自动动机构**：R2R 只在前端读取上膛后的双端观测力并更新偏置，绝不触发任何上膛/退膛/运动指令。
- **抓拍时机与防重入**：
  - 监听 `TelemetryFast`：当满足 `latch_state === 1 (Latched)`、`(safety_flags & 32) === 0`（流程空闲）、`(safety_flags & 1) === 0`（滑块已回顶）、`fault === 0` 且本上膛周期尚未采样（`!r2rSampledThisCock`）时：
    1. 稳态等待 `500 ms`（避开刚锁止瞬态振动）；
    2. 连续采集 `10` 帧有效测力样本（要求 `F_L > 80 N && F_R > 80 N`，过滤未上膛/传感器离线值），取均值 `F_actual` 与当前 `pitch_pos_mm`；
    3. 置 `r2rSampledThisCock = true`（直到 `latch_state === 2` 退膛后才复位，确保一次上膛只算一次偏置）。
- **校偏更新规则**：
  - 仅当本次上膛前记录了有效目标 `lastAppliedTargetN > 0` 且 `|pitch_pos_mm - lastAppliedPitchMm| <= 2.0 mm`（期间未被摇杆大幅改位）时执行校偏：
    - `err_n = lastAppliedTargetN - F_actual`；
    - **死区**：`|err_n| <= 1.5 N`（大于双端均值 `1.03 N` 量化步进）→ 显示「上膛校验通过（误差在 ±1.5 N 内）」，不改 `r2r_bias_mm`；
    - **超差更新**：`|err_n| > 1.5 N` → 计算 `delta_mm = Clamp(-0.7 * err_n * complianceMmPerN, -15.0, +15.0)`（阻尼系数 `0.7` 防过调，默认柔度 `complianceMmPerN = 3.0 mm/N` 可在面板微调），更新 `r2r_bias_mm = Clamp(r2r_bias_mm + delta_mm, -40.0, +40.0)` 并存 `localStorage`。
  - **交互与复位**：
    - 提供「自动更新 R2R 偏置」开关（默认开启；关闭时仅显示建议值，需手动点「采纳修正」）；
    - 提供「清零 R2R 偏置」按钮（换新皮筋/重装后一键归零）；
    - 超差时校验卡片标黄提示：`实测 F_actual（差 ΔF N），R2R 偏置已更新；本发要重调请手动退膛后再点「应用目标」，否则下一发自动补偿`。

### 3.3 UI 门控与交互文案更新
- **`computeTensionGate(d)` 8 项门控**：将第 4 项由 `已上膛锁止 (latch_state === 1)` 改回 **`已退膛且已放开 (latch_state === 2)`**，其余 7 项与 5r 一致（手动模式、瞄准组左拨杆上、pitch 摇杆回中 `|rc_right_y| <= 0.05`、pitch 已回零、无故障/无急停/非比赛占用、流程空闲、滑块未托持）。
- **按钮与状态徽章**：
  - 「应用目标」：复查 `gate.all`，下发 `param_set(48, pitch_cmd_mm)` 并记下 `lastAppliedTargetN`、`lastAppliedPitchMm`；
  - 「停止定位（写 48=-100）」：始终可点，下发 `param_set(48, -100)`；
  - 状态徽章：`未启用` / `空载定位中` / `已到位（待上膛校验）` / `触及软限位` / `已上膛·校验通过` / `已上膛·建议复调`。
  - 常驻提示更新为清晰三步操作：「退膛松弦（latch=2）+ 手动 Aim 组 + 摇杆回中 → 应用目标走 pitch → 上膛（latch=1）自动校验实测力并更新 R2R 偏置；切组/上膛/推摇杆立即刹停且切回不自启动」。

---

## 4. 测试、构建与台架验收

### 4.1 主机单元测试（`test/host_test.cpp`）
1. **参数表与写参门控**：
   - 验证 `ParamId 48` 名称/范围 `[-100, 120]` / 默认 `-100` / 夹紧，`49/50` 返回 `UnknownParam`；
   - `Released + Manual + Aim` 写 `48 = 50.5` → `Ok` 且 `CommitSwap` 成功，`ActiveTensionSeq()` 递增；
   - `Released + Manual + Aim` 写 `48 = 0.0`（合法物理位置 0 mm）→ `Ok` 且触发武装（验证 `0` 不会误判为停止）；
   - `Latched` / `Unknown` / `Slider` 组写 `48 = 50.5` → `ForbiddenState`；
   - `Latched` / `Slider` / `Powerless` 写 `48 = -100.0`（停止）→ `Ok` 且 `CommitSwap` 成功，`armed` 清零；
   - 普通参数在 `Latched` 态仍 `ForbiddenState`。
2. **状态机与安全**：
   - `Moving` 仅输出一次 `start_ramp = true`（零分段顿挫），`pitch_settled` 连续 100 ms → `Reached` 进 `Hold`；
   - 请求 `+100.0 mm` 夹紧到 `+95.0 mm`、到位发 `LimitHit`；请求 `-80.0 mm` 夹紧到 `-75.0 mm`、到位发 `LimitHit`；
   - `25000 ms` 未停稳 → `stop_hold = true` + `Stopped` 进 `Hold`；
   - `allow` 下降沿（切组/推摇杆/上膛/停止）→ `armed` 清零，切回 Aim 组不自启动；
   - 纯逻辑依赖检查零输出（`src/tension_aim.{hpp,cpp}` 无 LibXR/HAL/FreeRTOS）。

### 4.2 固件构建与前端验证
- 删除旧 `app_main.cpp.obj` 及改动文件对应 obj（防 `sizeof(DartLauncher)` 变化引发 `.bss` 踩坏 `HardFault`），执行 `cmake --build --preset debug -j 1` 零 warning 零 error，核对 `DevC.bin` 大小与哈希。
- DartStudio：`node --check` 内联脚本通过，`python -m unittest test_protocol test_sessions` 13 tests 全绿。

### 4.3 台架验收步骤（无镖、前方无人、人员远离发射方向）
1. **退膛空载定位**：全轴回零并确认 `latch=2 (Released)` → 切手动 Aim 组回中 → UI 8 项门控全绿 → 选 `21.4 m`（基础 `50.5 mm`）点「应用目标」→ 观察 `pitch` 以 `10 mm/s` **连续一次平滑走到 50.5 mm 停稳**，串口打印 `预紧到位`，`fault=0`。
2. **中断与防自启**：大行程定位中途切到滑块组 → 立即刹停；切回 Aim 组 → 保持静止不自启；推右手 Y 摇杆 → 摇杆立即接管；点「停止定位」→ 立即停住且返回 `OK`。
3. **软限位验证**：滑到 `15.0 m` 应用 → 平滑停在 `+95.0 mm` 并打印 `预紧触限`，`fault=0`。
4. **上膛测力校验与 R2R 闭环**：
   - 切滑块组无镖空上膛（`latch=1`）→ UI 门控自动变红，上膛稳态 0.5 s 后自动抓拍双端实测力 `F_actual`，显示与目标力偏差及更新后的 `r2r_bias_mm`；
   - 若偏差超 `±1.5 N`，手动退膛（`latch=2`）→ 切 Aim 组再次点「应用目标」→ 观察 `pitch` 自动叠加偏置修正位 → 再上膛验证实测力收敛进 `±1.5 N`（校验通过）。
5. **实打采数**：确认无误后装镖，按统一口径（靶心/地面分表）逐发采集并利用「记录当前点」导出 CSV 优化映射表。

### 4.4 风险与边界
- **上膛态不移动 `pitch`**：彻底规避单电机拉不动/堵转/联轴器打滑风险。
- **跨周期收敛速度**：首轮新皮筋若偏离较大，最多需要 1 次「退膛→复调→再上膛」；之后同一套皮筋连打时 R2R 自动随每发吸收缓慢衰减。
- **浏览器 `localStorage` 作用域**：R2R 偏置与映射表存于当前浏览器本地域（`127.0.0.1:8760`），换机器或清缓存会回到默认 3 点 + `bias = 0`，换新皮筋时需记得点「清零 R2R 偏置」。

---

## 5. 改动文件清单与严禁触碰清单

### 允许改动
1. `dart-fw/Modules/local/DartLauncher/src/dart_params.hpp`（精简 5s 定位常量，保留 `kTensionPitchSpeed`、`kTensionAimStableMs`、`kTensionAimTotalTimeoutMs`、新增 `kTensionPitchDisableMm = -100.0` / `kTensionPitchDisableThresholdMm = -99.0`）
2. `dart-fw/Modules/local/DartLauncher/src/tunable_params.hpp`
3. `dart-fw/Modules/local/DartLauncher/src/tunable_params.cpp`
4. `dart-fw/Modules/local/DartLauncher/src/tension_aim.hpp`
5. `dart-fw/Modules/local/DartLauncher/src/tension_aim.cpp`
6. `dart-fw/Modules/local/DartLauncher/src/hw/launcher_hw.cpp`（`UpdateTensionAim`、`CommitParams`）
7. `dart-fw/Modules/local/DartLauncher/test/host_test.cpp`
8. `dart-fw/Modules/local/DartLauncher/README.md`
9. `tools/dart_studio/web/index.html`（及少量 `web/style.css`）

### 严禁触碰
- `src/safety.{hpp,cpp}`、`src/launch_sequence.{hpp,cpp}`、`src/match_flow.{hpp,cpp}`、`src/mode_logic.{hpp,cpp}`、`src/host_protocol.{hpp,cpp}`、`src/vision_aim.{hpp,cpp}`、`src/hw/tension_port.{hpp,cpp}`、`src/motor_axis.{hpp,cpp}`（5r 已加的 `TrackRamp` 可保留不动，5s 直接用 `RampTo`）。
- `tools/dart_studio/{protocol.py,server.py,transport.py,scope.js,twin.py}`。
- `xrobot.lock`、YAML、`User/xrobot_main.hpp`（严禁运行 `xrobot setup` / `xrobot gen`）。

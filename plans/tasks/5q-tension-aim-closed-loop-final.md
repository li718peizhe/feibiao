# 任务 5q 定稿：拉力瞄准闭环（距离滑条 → 目标拉力 → pitch 自动调整）

- **日期**：2026-12-24
- **状态**：已规划（A/B 合稿）
- **需求**：DartStudio 增加「拉力控制」：距离滑条 15.0–25.0 m，应用后把皮筋预紧拉力（`pitch` 丝杠轴）自动调到该距离对应拉力；今晚先能用的闭环，同时继续采「拉力—落点」数据优化。
- **工作副本**：`C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher`（`snapshot/local-working-copy`，HEAD `731573c`，工作区干净）；上位机 `C:\Users\Lenovo\Desktop\xrobot\tools\dart_studio`。
- **禁止**：运行 `xrobot setup` / `xrobot gen`（`xrobot.lock` 锁旧模块）；不改 `xrobot.lock`、YAML、`User/xrobot_main.hpp`。
- **卡住就停下汇报，不要自己乱改**；不 push、不开 PR、不烧录（烧录由用户做）。

---

## 一、方案对比与采纳

| # | 分歧点 | A 版（主对话） | B 版（planner） | 采纳 | 理由 |
|---|---|---|---|---|---|
| 1 | 闭环位置 | 固件闭环 + 上位机映射 | 同 | **B（同 A）** | 10 ms 拍直接读 `mode/group/latch/fault/busy`，断链不失控；复用 `PARAM_SET`，零协议/遥测改动；映射表在 UI，今晚改表不重烧 |
| 2 | 参数编号 | 目标 47、容差 48 | 47 预留 5p，5q 用 48/49/50，并把 `host_port` 参数缓冲 48→64 | **B** | 避免与 5p（视觉容差固化）撞号；buffer 扩容是实际需要（38 项 + 5l 8 项 + 本任务 3 项接近 48） |
| 3 | 控制量 | 双端均值，两端均须有效 | 双端算术均值，强制双站 `valid && samples>0 && age≤500 ms` | **B** | 单边静默降级会让均值跳约 2.3 N（≈8 mm 误动）；命名统一「双端观测均值」，不称合力 |
| 4 | 控制律 | 连续采样 + 每 0.25 s 步进，增益 3.5 mm/N，单步 ≤6 mm，40 步/30 s | 停稳→延时→采 4 帧→比例步进，增益 2.5 mm/N，单步 ≤15 mm，14 步/25 s | **B** | RS485 9600 轮询慢、有滤波与 1.03 N 量化；停稳+延时+4 帧平均更稳，避免极限环；2.5 mm/N 为欠松弛（实测柔度 2.6~3.7 mm/N） |
| 5 | 容差 | 2.0 N | 1.5 N（> 1.03 N 量化步进） | **B** | 防相邻 raw 间来回拉锯；在线可调 |
| 6 | 到位后蠕变 | 未明确 | 不自动追，需重新「应用」 | **B** | 采数与上膛前避免丝杠自己蠕动；同值重写也会触发参数版本递增→Reset |
| 7 | 门控-上膛态 | 仅 `latch == Released` | 允许 `Unknown` + `Released`，仅禁 `Latched` | **A（更保守）** | 断电前可能仍上着膛，开机 `latch=Unknown` 不能证明未上膛；首次调拉力前先拨轮下探测或上膛后正常退膛。参数写入仍按 `CanWriteParams`（Unknown 可写，但闭环不动） |
| 8 | 门控撤回时 | 无明确 | 下降沿 `HoldPosition()` 刹停残留 `RampTo` | **B** | `RampTo` 不会因门控失效自动停；不停会继续走到旧终点（切组/停止时危险）。采纳并收紧为「pitch 已回零、非回零中即 Hold，不要求 `!Busy`」，避免装填期间残留斜坡继续动 pitch |
| 9 | 参数化程度 | 2 个参数（目标/容差），增益为常量 | 3 个参数（目标/容差/增益） | **B** | 今晚现场刚度不确定，增益可在线调；`gain=0` 即冻结 |
| 10 | 状态面板/采数辅助 | 状态卡 + 数值覆盖 | 额外：直输拉力模式、可编辑映射点（`localStorage`）、抓拍 CSV 行、门控原因提示、15 m 不可达估算提示 | **B** | 今晚采数效率优先；全部前端实现，无后端改动 |

**保留 A 版的两点**：`ParamId 48` 目标力为 `0` 即关闭（默认 0，烧录后不主动动 pitch）；日志总量稀疏、≤64 B、只边沿触发。

---

## 二、目标与非目标

### 目标
1. 固件新增纯逻辑拉力闭环：手动 Aim 组空闲、已放开（未上膛）、无故障时，把 `pitch` 自动调到目标拉力（双端均值）±1.5 N 并保持。
2. DartStudio 新增「拉力控制」页：距离滑条 15.0–25.0 m → 占位映射 → 目标拉力 → 应用/停止；实时显示左右力、均值、目标、偏差、pitch、状态。
3. 今晚继续采数据：每发记录口径统一（靶心/地面分表），数据回来再拟合曲线替换映射表（后续小步，不在本任务）。

### 非目标
- 不参与发射/上膛/退膛/装填/比赛流程；不改 `Safety`、`FireBlocker`、`Aimed()`、`SliderMustHold`、`LockOpenAllowed`、`MatchFlow`、`ModeLogic`、`LaunchSequence` 的判据与行为；闭环永不产生 `SafetyFault`。
- 不新增/不重排遥测帧，不新增二进制帧类型；不改 RS485 标定/协议、视觉协议、BIAO、`vision_aim`。
- 不做弹道物理建模、不做自动拟合、不做参数 Flash 持久化、不做自动模式预调、不做多段 PID。

---

## 三、固件设计

### 3.1 参数（`tunable_params.hpp/.cpp`）
- `ParamId::TensionTargetN = 48`：`"kTensionTargetN"`，范围 `0..230`，默认 `0`，`clamp_on_oob=true`；`0` = 关闭闭环。
- `ParamId::TensionAimToleranceN = 49`：`"kTensionAimToleranceN"`，范围 `0.5..10`，默认 `1.5`，`clamp_on_oob=true`。
- `ParamId::TensionPitchGain = 50`：`"kTensionPitchGain"`，范围 `0..0.010`（m/N），默认 `0.0025`，`clamp_on_oob=true`；`0` = 冻结。
- `47` 预留不实现（5p 未定）。`37..44` 继续留给 5l。
- `RuntimeParams` 增 `double tension_target_n / tension_aim_tolerance_n / tension_pitch_gain`；`ReadField/WriteField/kParamTable` 同步。
- `src/hw/host_port.cpp` 的 `ParamList` 缓冲 `std::array<float,48>` 扩到 `64`。

### 3.2 常数（`dart_params.hpp`）
- 换算（与 `launcher_hw.cpp` 现有换算同源，抽成常量，两处引用同一组，避免公式分叉）：
  `kTensionLeftZeroRaw = 5.0`、`kTensionRightZeroRaw = 4.0`、`kTensionNPerRaw = 2.06`。
- 控制：`kTensionPitchSpeed = 0.010`（m/s，= 回零后手动点动上限）、`kTensionAimMaxStepM = 0.015`、`kTensionAimStableMs = 100`、`kTensionAimDelayMs = 300`、`kTensionAimSampleFrames = 4`、`kTensionAimFreshMs = 500`、`kTensionAimCollectTimeoutMs = 1200`、`kTensionAimSettleTimeoutMs = 4000`、`kTensionAimMaxMoves = 14`、`kTensionAimTotalTimeoutMs = 25000`。

### 3.3 纯逻辑 `src/tension_aim.{hpp,cpp}`（零 LibXR/HAL/FreeRTOS 依赖）
状态：`Disabled / WaitSettle / WaitDelay / Collect / Hold`。

输入 `TensionAimInput`：`now_ms`、`allow`、`target_n`、`tolerance_n`、`gain_m_per_n`、`force_left_n/force_right_n`（已换算 N）、`left_valid/right_valid`、`left_samples/right_samples`、`left_age_ms/right_age_ms`、`pitch_settled`、`pitch_target`、`pitch_min`、`pitch_max`。

输出 `TensionAimOutput`：`set_target`、`target_m`、`state`、`event ∈ {None, Reached, LimitHit, SensorStale, Stopped}`。

逻辑：
- `!allow || target_n <= 0 || gain <= 0` → `Disabled`，不输出。
- `WaitSettle`：`pitch_settled` 连续 100 ms；超过 4 s 未停稳 → `Hold/Stopped`。
- `WaitDelay`：等 300 ms；期间 `pitch_settled` 丢失退回 `WaitSettle`。
- `Collect`：要求两站 `valid && samples>0 && age_ms<=500`，且 `left/right.samples` 有新样本；取 4 帧均值：
  - `F_obs = 0.5*(F_L + F_R)`；`err = target_n - F_obs`；
  - `|err| <= tolerance_n` → `Hold/Reached`；
  - `moves >= 14` 或总时长 ≥ 25 s → `Hold/Stopped`；
  - `delta_m = Clamp(-gain * err, -0.015, +0.015)`；`desired = Clamp(pitch_target + delta_m, pitch_min, pitch_max)`；
  - 若 `|desired - pitch_target| < 1e-4`（夹死）且仍超差 → `Hold/LimitHit`；
  - 否则输出 `set_target=true, target_m=desired`，`++moves`，回 `WaitSettle`。
- `Hold`：不再发新目标，直到 `Reset()`（参数版本变化或门控下降沿）。
- 测力失效（任一无效/过旧/4 帧收集超 1200 ms）→ `Hold/SensorStale`。

### 3.4 适配层 `hw/launcher_hw.{hpp,cpp}`
- 成员 `TensionAim tension_aim_{}; bool prev_tension_allow_ = false;`；新增 `void UpdateTensionAim();`
- 调用点：每 10 ms 拍 `UpdateVisionAim()` **之后**、`sequence_.Tick()` 之前（与视觉同节拍，不抢流程）。
- `allow`（全部为真）：
  1. `kPitchInstalled`；
  2. `pitch_.Axis().Homed() && !Homing(pitch_.Axis())`；
  3. `command_.mode == Mode::Manual`；
  4. `command_.group == ManualGroup::Aim && command_.pitch_rate == 0.0`；
  5. `state_.latch_state == LatchState::Released`（**采纳 A：Unknown 不允许动**，防断电前仍上着膛）；
  6. `!sequence_.Busy() && !Safety::SliderMustHold(state_)`；
  7. `state_.fault == SafetyFault::None && !command_.estop && !command_.match_override && !command_.leave_manual`；
  8. `state_.remote_online`；
  9. `active_params_.tension_target_n > 0 && active_params_.tension_pitch_gain > 0`。
- 测力：`tension_rs485_.Read()`；`F_L=(left.raw + 5)*2.06`、`F_R=(right.raw + 4)*2.06`（用 3.2 常量）。
- 输出：`pitch_.Axis().RampTo(out.target_m, kTensionPitchSpeed)`。
- **门控下降沿刹停**：`prev_tension_allow_ && !allow && pitch_.Axis().Homed() && !Homing(pitch_.Axis())` → `pitch_.Axis().HoldPosition()`（不要求 `!Busy`；序列自己的 `SetPitch` 后续仍可接管）；`tension_aim_.Reset()` 随后。
- 参数版本切换时（现有 `applied_params_version_` 变化处）同时 `tension_aim_.Reset()`。
- 边沿日志（≤64 B，只在事件变化打）：
  - `Reached`：`XR_LOG_INFO("拉力到位 %.1f/%.1fN pi=%.1fmm", F_obs, target_n, pitch_mm)`
  - `LimitHit`：`XR_LOG_WARN("拉力触限 %.1f/%.1fN pi=%.1fmm", ...)`
  - `SensorStale`：`XR_LOG_WARN("拉力测力失效，闭环停止")`
  - `Stopped`：`XR_LOG_WARN("拉力闭环停止 %.1f/%.1fN", F_obs, target_n)`
- 不动 `PublishHostSnapshot` 的帧布局（仅把力换算改为引用常量）。

### 3.5 方向（先仿真确认，台架首步核对）
- 目标力 > 实测 → 需加力 → `pitch` 减小（向下）→ 拉力增大；目标力 < 实测 → `pitch` 增大（向上）→ 拉力减小。
- 上下软限位 `[-0.075, +0.095] m` 双层：`tension_aim` 先夹，`MotorAxis::RampTo` 再夹；夹死后仍超差即 `LimitHit` 停，不报故障。

---

## 四、DartStudio 设计（前端为主，后端零改）

- 只改 `tools/dart_studio/web/index.html`、`web/style.css`；`server.py`、`protocol.py`、`transport.py`、`scope.js`、`twin.py` 不改。
- 新增右栏标签「拉力控制」（`#tabTension`）：
  1. **门控状态条**：手动模式/无故障/已退膛且已放开/`pitch` 已回零/流程空闲/滑块未托持/遥控在线；不满足时显示原因并灰置「应用」。
  2. **两种模式**：`距离滑条 15.0–25.0 m（0.1）` 与 `直输目标拉力 (N)`；另有「应用目标」「停止闭环」按钮。
  3. **下发**：点击应用才发，拖滑条不发；走 `send({action:"param_set", param_id:48, value:...})`，**绕开** `submitParam()` 的 >50% 确认弹窗；「停止」写 `48=0`。容差/增益在「在线调参」页改（`49/50`）。
  4. **实时卡**：`F_L`、`F_R`、`双端观测均值（非合力）`、目标、偏差、`pitch_pos`、`pitch_target`、状态徽章（未启用/等待停稳/采样/已到位/触及软限位/测力失效）。
  5. **映射表**：内置 3 点占位，可编辑、增删、重置、存 `localStorage`：
     - `(16.2 m, 164.8 N, "1.4m 靶心实测", pitch≈89.6 mm)`
     - `(21.4 m, 179.5 N, "地面实测", pitch≈50.5 mm)`
     - `(22.39 m, 185.5 N, "地面实测", pitch≈27.7 mm)`
     - 区间内分段线性；`<16.2` 按 2.83 N/m 外推（15.0 m≈161.4 N），`>22.39` 按 3.35 N/m 外推（25 m≈194.2 N），上限钳在 220 N。
     - 页面固定黄色提示：「3 点混合口径占位曲线（16.2 m 为 1.4 m 靶心，21.4/22.39 m 为地面落点），待今晚补采修正」；落入外推区显示「外推（未实测）」。
  6. **15 m 不可达提示**：`est_pitch_mm = 89.6 - (target_n - 164.8)/0.33`；>95 时橙色提示「预计超出 +95 mm 上软限位，15 m 可能机械不可达，闭环将停在软限位、不报错」。
  7. **采数辅助**：「记录当前点」抓 `(时间, 距离输入, pitch_pos, F_L, F_R, 均值)` 生成 CSV 行可复制。
- `classifyParamGroup()` 增加 `tension` 分组（`48/49/50` 在线调参可见）。

---

## 五、改动文件清单

**新增**
- `src/tension_aim.hpp`、`src/tension_aim.cpp`

**修改**
- `src/dart_params.hpp`（换算/控制常数）
- `src/tunable_params.hpp` / `.cpp`（`ParamId 48..50`、字段、表、读写）
- `src/hw/host_port.cpp`（`ParamList` 缓冲 48→64）
- `src/hw/launcher_hw.hpp` / `.cpp`（成员、`UpdateTensionAim()`、调用点、Reset、下降沿 `HoldPosition`、力换算引用常量）
- `test/host_test.cpp`（`TestFiveQ()` + 既有断言同步）
- `README.md`（拉力控制页、参数、门控、操作与安全）
- `tools/dart_studio/web/index.html`、`web/style.css`
- `handoff.md`（主对话维护）

**不改**：`safety.*`、`launch_sequence.*`、`match_flow.*`、`mode_logic.*`、`motor_axis.*`、`host_protocol.*`、`vision_aim.*`、`vision_frame.*`、`tension_modbus.*`、`hw/tension_port.*`、`buzzer_pattern.*`、`artisans_dart.yaml`、`User/xrobot_main.hpp`、`xrobot.lock`、`tools/dart_studio/{server,protocol,transport}.py`、`scope.js`、`twin.py`。

---

## 六、阶段划分

1. **阶段 1（worker）**：固件纯逻辑 + 参数 + 适配层 + 主机测试 + README。
2. **阶段 2（worker）**：DartStudio 前端页面与提示。
3. **阶段 3**：主机回归、纯逻辑依赖检查、固件构建（确认 `app_main.cpp.obj` 重编）、reviewer 审查（`APPROVED`）。
4. **阶段 4（用户，今晚）**：烧录、台架闭环验证、逐发采数。
5. **阶段 5（后续，不在本任务）**：用今晚数据拟合距离—拉力曲线，替换 UI 映射表；再决定是否做位置前馈/持久化默认参数。

---

## 七、验证与验收

### 7.1 主机测试
```powershell
$env:PATH = "C:\Users\Lenovo\AppData\Local\Programs\Webots\msys64\mingw64\bin;" + $env:PATH
Set-Location C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher
$src = (Get-ChildItem src\*.cpp).FullName
g++ -std=c++17 -Wall -Wextra -Werror -O1 -Isrc test\host_test.cpp $src -o build-host\host_test.exe
.\build-host\host_test.exe
```
- PASS，新增 `TestFiveQ`：
  1. `48..50` 默认值/范围夹紧/`SchemaHash` 变化；`CanWriteParams` 在上膛、自动、忙、故障、`slider_must_hold` 时拒绝；
  2. 方向：目标 > 实测 → 输出 `target_m < pitch_target`；目标 < 实测 → 输出 `target_m > pitch_target`；
  3. 单步 ≤15 mm；`pitch_settled` 100 ms / 延时 300 ms / 4 帧平均后收敛到 `|err|≤1.5` → `Reached`；
  4. `Hold` 后 `F_obs` 漂 2 N 不再发新目标，`Reset()` 后才可再动；
  5. 软限位饱和（`+95/-75 mm`）→ `LimitHit`、无输出、无故障；
  6. 任一测力无效/过旧/收集超时 → `SensorStale`、无输出；
  7. `allow=false`、`target=0`、`gain=0` → `Disabled` 不动；14 步/25 s 超限 → `Stopped`。
- 纯逻辑依赖检查零输出：
  `Select-String -Path src\*.hpp, src\*.cpp -Pattern '#include\s*[<"](libxr|stm32|cmsis|FreeRTOS|main\.h)|#define'`
- `hx711_port_test.exe` PASS 2193；DartStudio `python -m unittest test_protocol test_sessions` 通过；`node --check` 前端内联脚本/`scope.js`（如改）。
- 规范：`src/` 无新增 `vector/function`/异常/RTTI/宏；日志 ≤64 B；不写防御性代码；只改允许文件。

### 7.2 固件构建
- `cmake --build --preset debug -j 1` 零错、模块零新警告。
- `LauncherHardware` 新增成员会改 `sizeof(DartLauncher)`：确认 `app_main.cpp.obj`、`launcher_hw.cpp.obj`、`tunable_params.cpp.obj`、`host_port.cpp.obj`、`tension_aim.cpp.obj` 重编（必要时先删除旧 `app_main.cpp.obj` 再构建，**绝不跑 `xrobot setup/gen`**）。
- 记录 `build/debug/DevC.elf`/`DevC.bin` SHA-256、字节数、RAM/FLASH，与 5o 基线（RAM 35576 B / FLASH 259396 B / BIN 259396 B）对比。

### 7.3 审查
- reviewer 独立复跑主机测试/依赖检查/构建；重点：力方向、软限位、测力失效、门控是否可能在上膛时动 pitch、下降沿刹停、日志长度、未改安全/流程/遥测、无防御性代码。`APPROVED` 才交烧录。

### 7.4 台架与今晚验收（用户）
1. 烧录前：退膛、不带镖、解除储能、手离开机构、前方无人；烧录用 1000 kHz `reset halt` 序列（handoff 第七节），看到 `verified` 等效成功。
2. 回零；手动 Aim 组：`48=0` 时应用不动作；设 `±(当前力±4 N)`，确认「加力向下、减力向上」、速度 ≤10 mm/s、收敛 ±1.5 N、`fault=0`。
3. 中途推右手 Y、切组、点「停止闭环」→ pitch 立即停住（下降沿 `HoldPosition` 生效）。
4. 上膛（`latch=Latched`）或切自动 → `PARAM_SET` 返回 `ForbiddenState`，pitch 不动。
5. 滑条 15.0 m → UI 显示超软限位提示；闭环停在约 +95 mm 报 `拉力触限`，不报故障；记录该力为当前最近可达距离。
6. 逐发采数：`目标类型（1.4 m 靶心 / 地面）`、仰角、`pitch_pos`、`F_L`、`F_R`、均值、实测落点、横向偏差、皮筋累计发数；落 `records/20261224_tension_loop/` 与 `measurements.csv`。全程 `fault=0`、四发流程无变化。

**验收标准**：主机 PASS + 依赖检查零输出 + 构建零错、obj 重编核对；reviewer `APPROVED`；台架 1–6 通过，尤其「上膛不动 pitch」「切组/停止即停」「到限位安全停」「力方向正确」。

---

## 八、风险与回滚
- **15 m 可能不可达**：软限位停 + UI 估算提示；不硬压、不改软限位；确需 15 m 另行机械调整。
- **刚度非线性/皮筋老化**：增益在线可调（`50`），默认欠松弛；不追蠕变。
- **映射表只是占位**：口径不一致，今晚数据必须统一；曲线拟合后续做。
- **构建漏编 `app_main.cpp.obj`**：按 7.2 强制核对（5c 曾因此开机 HardFault）。
- **回滚**：运行期 `48=0`/`50=0` 或断复位即失效；固件回退重烧 5o 镜像（`731573c`，`DevC.bin` 259396 B）；前端可单独回退 `web/`。

## 九、需人工确认（默认已取保守值，用户不反对即按此执行）
1. **上膛态门控**：采纳「仅 `latch==Released` 允许动 pitch」，每次调拉力前需确认已退膛/已放开（开机 `Unknown` 先探测或上膛后退膛）。
2. **参数号**：`48/49/50` 给 5q，`47` 预留给 5p（不实现）。
3. **15 m 处理**：默认停在 +95 mm 软限位并提示，不报故障、不做机械硬压。

# 任务 5q A 版方案（主对话）：拉力瞄准闭环（距离滑条 → 目标拉力 → pitch 自动调整）

- **日期**：2026-12-24
- **状态**：A 版草稿（待 planner B 版对比）
- **任务号**：5q（5p 保留给视觉容差固化的候选小任务，不占用）
- **需求来源**：2026-12-24 用户指令「上位机增加一个拉力控制器，一条距离进度条，滑到 14 米（后改 15 米为最低）就把拉力自动调到该距离对应的拉力；今晚先闭环凑合一下，今晚继续收集数据优化」
- **目标工作副本**：`C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher`（分支 `snapshot/local-working-copy`，HEAD `731573c`，工作区干净）；上位机 `C:\Users\Lenovo\Desktop\xrobot\tools\dart_studio`；**不跑 `xrobot setup`/`xrobot gen`**（`xrobot.lock` 锁在 `e17b490`，会把模块退回旧版）

---

## 一、背景与现状（2026-12-24 代码与数据核对）

1. **拉力目前只读，不参与控制**：`tension_modbus.{hpp,cpp}` + `hw/tension_port.{hpp,cpp}` 异步轮询左右站（左 `addr=2`、右 `addr=1`），`TensionSnapshot` 含 `raw/samples/valid/age_ms`；`hw/launcher_hw.cpp` 把力换算进 `TelemetryFast`：`rs485_l_force_x10 = (raw + 5) * 20.6`、`rs485_r_force_x10 = (raw + 4) * 20.6`，即 `N = (raw + 5) * 2.06`（左）、`(raw + 4) * 2.06`（右）。**双端观测力分别记录，不把标量和称合力**，本任务控制量拟用两端观测力均值，命名/界面都写「均值」，不写「合力」。
2. **pitch 即皮筋预紧丝杠轴**：`dart_params.hpp` 中 `kPitchTop=0.100 m`、`kPitchBottom=-0.075 m`、`kPitchTopLimit=0.095 m`；`MotorAxis` 提供 `Minimum()/Maximum()/Target()/Position()/Settled()/RampTo(pos, rate)`；回零后点动限速 10 mm/s，保持电流上限 1738（回零后）/869（未回零点动，顶上端不得超）。`LauncherHardware::SetPitch()` 只 `SetTarget`，无独立速度限速，控制循环里应使用 `RampTo(target, kTensionAimSpeed)`。
3. **在线调参框架可直接复用**：`tunable_params.hpp` 白名单 `ParamId 1..46`（5m 占用 45/46），`CanWriteParams()` 要求 `mode ∈ {Powerless, Manual}`、无故障、非 `busy/homing/cocking/decocking/match_override/estop/slider_must_hold`、`latch_state != Latched`；DartStudio 的「在线调参」页从固件 `PARAM_LIST/PARAM_INFO` 动态生成控件，新增参数自动出现。
4. **遥测已有全部所需量**：`TelemetryFast`（103 B）含 `pitch_target/pitch_pos/pitch_vel`、`rs485_l_force_x10/rs485_r_force_x10`、`rs485_l_raw/rs485_r_raw`；`TelemetryEvent` 含每发 `pitch_mm`。本任务不新增/不重排遥测字段。
5. **闭环先例**：`vision_aim.{hpp,cpp}` 五状态机 + `LauncherHardware::UpdateVisionAim()` 每 10 ms 拍调用、`RampTo` 限速、稀疏 ≤64 B 边沿日志、视觉永不产生 `SafetyFault`；本任务照此结构新增 pitch 力闭环，避免另起一套风格。
6. **现有「拉力—落点」数据（口径不一致，仅作方向参考）**：
   - 2026-12-23 `pitch=89.60 mm`、左/右端 `166.9/162.7 N` → 靶心 1.4 m 高、水平 **16.2 m**、仰角 37°，第 3/4 发命中。
   - 同日第一轮 `pitch=50.52 mm`、`181.8/177.2 N` → 地面落点约 **21.4 m**（用户总述）；`pitch=27.72 mm`、`~188/183 N` → 地面落点 **22.39±0.18 m**。
   - **16.2 m 是 1.4 m 高靶心距离，21.4/22.4 m 是地面落点，几何口径不同，不能直接插成一条曲线**；且线性外推 19.4 m 已被 12-23 数据否掉。今晚数据须统一为「靶心 1.4 m 高、37°、逐发卷尺量水平距离」。
   - 现有斜率只够做**占位初值**：约 `+2.6 N/m`（16.2 m 的均值 ≈164.8 N），`pitch` 越大力越小（约 `0.27 N/mm`）。
7. **机械可达性预判**：按 `pitch 89.6 mm ↔ 16.2 m`、约 7.5 mm/m 的斜率，**15 m 会要求 pitch ≳95 mm，超出软限位、逼近 100 mm 硬挡**。今晚重点验证 15 m 是否物理可达；不可达时控制器必须停在软限位并提示，不得硬压。

## 二、目标与边界

### 2.1 要做什么（今晚可用）
1. **固件新增拉力闭环**：`ParamId 47 TensionAimForceN`（目标两端观测力均值，0 = 关闭）、`ParamId 48 TensionAimToleranceN`（默认 2.0 N）。手动 Aim 组空闲时，pitch 自动小步调整到目标拉力；到位保持，不改任何发射/装填/安全流程。
2. **DartStudio 新增「拉力瞄准」页**：距离滑条 **15.0–25.0 m（步进 0.1 m）** → 按占位映射表换算目标拉力 → 「应用」经现有 `PARAM_SET` 写入 47；「停止」写 0。显示左右端力、均值、目标、误差、pitch 位置/是否到位、`到限位/测力超时` 状态。
3. **今晚采集数据继续**：按既有流程逐发记 `pitch`、左右端力、距离、横向偏差、发序；数据回来再拟合曲线并把映射表替换（曲线拟合属今晚数据之后的小步，不含在本任务内）。

### 2.2 明确不做
- 不改 `Safety`/`FireBlocker`/`Aimed()`/`SliderMustHold`/`LockOpenAllowed`/`MatchFlow`/`ModeLogic`/`LaunchSequence` 的行为与判据；拉力闭环**永不**产生 `SafetyFault`、不阻塞发射/装填/退膛/回零、不参与开火门控。
- 不新增/不重排遥测帧；不改视觉协议、BIAO、`vision_aim`；不改 `artisans_dart.yaml`/`xrobot_main.hpp`/`xrobot.lock`。
- 不在自动模式/比赛模式运行力闭环；不在已上膛（`latch==Latched`）时移动 pitch；不在流程忙、回零、手动点动 pitch 时抢动。
- 不做科学结论、不把占位映射当标定；不做 PID 调参、不做双端独立两路控制（今晚只按均值一路）。

## 三、A 版设计

### 3.1 新增纯逻辑 `src/tension_aim.{hpp,cpp}`
状态机：`Disabled / WaitSettle / Step / Settle / Aligned / GiveUp`（与 `vision_aim` 同风格，无 LibXR 依赖）。

输入（`TensionAimInput`）：
- `now_ms`；`allow`（外部门控）；`target_n`、`tolerance_n`；
- `measured_n`（两端观测力均值）、`measured_valid`（两端 `valid && age_ms<=1000`）；
- `pitch_settled`、`pitch_target`、`pitch_min`、`pitch_max`（`MotorAxis::Minimum/Maximum`）。

输出（`TensionAimOutput`）：
- `set_target`/`target_m`（一步最多一次，执行 `pitch_.Axis().RampTo(target_m, kTensionAimSpeed)`）；
- `state`；`event ∈ {None, Started, Aligned, Stopped, AtLimit, NoMeasure, Unstable}`。

控制律（增量位置式，不用 PID）：
- `!allow || target_n <= 0` → `Disabled`，不输出。
- `|e| <= tolerance_n`（`e = target_n - measured_n`）且 `pitch_settled` → `Aligned`，`event=Aligned`（边沿一次）。
- 未停稳 → `WaitSettle/Settle`；停稳后每 `kTensionAimPeriod=0.25 s` 才允许下一步。
- 步长 `dp_mm = clamp(-kTensionAimMmPerN * e, -kTensionAimStepMax, +kTensionAimStepMax)`；`kTensionAimMmPerN=3.5`、`kTensionAimStepMax=6 mm`（**符号**：目标力增大 → pitch 减小；第一次台架前先在主机仿真确认方向，现场首步观察）。
- 新目标 `pitch_target + dp`（增量），夹到 `[pitch_min, pitch_max]`；夹住后仍 `|e|>tol` → `AtLimit`、停、`event=AtLimit`（一次）。
- 保护：累计步数 > 40；或总时长 > 30 s；或测力无效连续 > 5 s；或步方向反转 > 6 次 → `GiveUp`（对应 `Unstable/NoMeasure`），停住不报故障。
- `Reset()` 在参数版本变化/门控断开时调用。

### 3.2 `hw/launcher_hw.{hpp,cpp}` 接入
- 新成员 `TensionAim tension_aim_{};`，`UpdateTensionAim()` 在每拍 `UpdateVisionAim()` 之后、`sequence_.Tick()` 之前调用（与视觉同一节拍，避免抢流程）。
- `allow`：`kPitchInstalled && pitch_.Axis().Homed() && !Homing(pitch_.Axis()) && mode==Manual && group==ManualGroup::Aim && command_.pitch_rate==0.0 && fault==None && !estop && remote_online && !leave_manual && !sequence_.Busy() && latch_state==LatchState::Released`。
- 测力：`tension_rs485_.Read()`；`left=(raw+5)*2.06`、`right=(raw+4)*2.06`；`measured=(left+right)/2`；`valid = left.valid && right.valid && age<=1000 ms`。换算常数与 `PublishHostSnapshot()` 共用（提取到 `dart_params.hpp` 的 `kTensionLeftZeroRaw/kTensionRightZeroRaw/kTensionNPerRaw`，两处引用，避免两份魔数）。
- 参数版本切换时 `tension_aim_.Reset()`（与 `vision_aim_.Reset()` 同处）。
- 边沿日志（≤64 B）：`拉力瞄准: 开始 %.0fN`、`到位 %.1fN`、`到限位 %.0fN`、`测力超时`、`震荡停止`。
- `OnMonitor()` 可选加一行 `Dart tension aim ...`（≤64 B，改变打印不影响协议）；默认做，便于串口直看。

### 3.3 参数与常数
- `tunable_params.hpp/cpp`：`TensionAimForceN = 47`（0..300，默认 0，`clamp_on_oob=true`，0 = 关闭）；`TensionAimToleranceN = 48`（0.5..20，默认 2.0，`clamp_on_oob=true`）；`RuntimeParams` 两字段 + `ReadField/WriteField`；`schema_hash` 自动变化（DartStudio 会自动重拉参数表）。
- `dart_params.hpp`：`constexpr double kTensionAimMmPerN = 3.5;`、`kTensionAimStepMax = 0.006;`、`kTensionAimSpeed = 0.010;`（m/s，与回零后点动同速）、`kTensionAimPeriod = 0.25;`、`kTensionAimTimeout = 30.0;`、`kTensionAimMaxSteps = 40;`、`kTensionAimStaleMs = 1000;`、`kTensionAimStaleGiveUp = 5.0;`；以及上述换算常数。默认力 `0` 保证烧录后不主动动 pitch。

### 3.4 DartStudio「拉力瞄准」页（`web/index.html` + `style.css`，必要时 `server.py` 无需改）
- 右栏新增 tab「拉力瞄准」：距离滑条 15.0–25.0 m、目标力数值框（可手改，覆盖映射）、「应用」「停止」按钮、只读状态卡（左右力/均值/目标/误差/pitch mm/`到位-调整中-到限位`）。
- 映射占位表（JS 常量，注释标明「占位，待 12-24 数据替换」）：`［(16.2,164.8),(21.4,179.5),(22.4,184.9)］`（均值），区间内线性插值、区间外按端点斜率外推并标「估算」；`15 m` 显示预计 pitch 与「可能超出软限位」提示。
- 下发：使用现有 `param_set`（47 = 目标 N；48 默认 2.0，不在 UI 每次重写）；应用前检查参数表中 47/48 存在，未连板时提示。
- 不改 `protocol.py`、`scope.js`、`twin.py`、websocket 广播结构；只读 `TelemetryFast` 已有字段。

### 3.5 台架/今晚操作顺序（写进 README）
1. 烧录后先 `pitch` 回零、`homed_mask` 含 pitch、锁止“已放开”（退膛）。
2. 手动 Aim 组（`R=M`、`L=U`），滑条 16.2 m → 目标 ≈165 N → 应用，观察 3~10 s 内收敛到 ±2 N，记录 `pitch`、左右力。
3. 依次试 20 m ≈181 N、22 m ≈185 N，每档稳定后记录；`0`/「停止」验证停住不动。
4. 试 15 m：若控制器报「到限位」且 pitch ≈95 mm，记该力为当前机械可打最近值，不改代码硬压。
5. 每档稳定后按现有四发流程发射、逐发记距离/横向偏差，落 `records/20261224_tension_loop/` 与 `measurements.csv`。
6. 全程 `fault=0`、不出现 `步骤超时`、发射/装填/退膛流程无变化。

## 四、改动文件清单

- 新增 `src/tension_aim.hpp`、`src/tension_aim.cpp`
- `src/dart_params.hpp`：常数
- `src/tunable_params.hpp/.cpp`：`ParamId 47/48`、`RuntimeParams` 字段、描述表、读写分支
- `src/hw/launcher_hw.hpp/.cpp`：成员、`UpdateTensionAim()`、调用点、参数版本 Reset、测力换算共用
- `test/host_test.cpp`：`TestFiveQ()` 与既有断言同步
- `README.md`：拉力瞄准页、参数、门控、今晚操作与安全
- `tools/dart_studio/web/index.html`、`web/style.css`：新页与映射表
- `plans/tasks/5q-*.md`、`handoff.md`：方案/交接（主对话维护）

**不改**：`safety.*`、`fire`/`launch_sequence.*`、`match_flow.*`、`mode_logic.*`、`motor_axis.*`、`host_protocol.*`、`vision_*`、`tension_modbus.*`、`hw/tension_port.*`（只读用）、`buzzer_pattern.*`、`artisans_dart.yaml`、`xrobot_main.hpp`、`xrobot.lock`、`plans/**` 其他文件。

## 五、验证方案

### A. 主机测试
```powershell
$env:PATH = "C:\Users\Lenovo\AppData\Local\Programs\Webots\msys64\mingw64\bin;" + $env:PATH
Set-Location C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher
$src = (Get-ChildItem src\*.cpp).FullName
g++ -std=c++17 -Wall -Wextra -Werror -O1 -Isrc test\host_test.cpp $src -o build-host\host_test.exe
.\build-host\host_test.exe
```
- PASS，新增 `TestFiveQ`：
  1. `target=0`/`allow=false` → 无输出；
  2. `e` 在容差内且 `pitch_settled` → `Aligned`、无 `set_target`；
  3. 目标力增大 → 输出目标位置**减小**（方向）；目标力减小 → 增大；
  4. 步长夹在 ±6 mm、每 0.25 s 至多一步；
  5. 目标被软限位夹住且仍超差 → `AtLimit` 且不再输出；
  6. 测力无效 >5 s → `GiveUp`，无异常/无断言触发；
  7. `Reset()` 清状态。
- 纯逻辑依赖检查零输出：`Select-String -Path src\*.hpp, src\*.cpp -Pattern '#include\s*[<"](libxr|stm32|cmsis|FreeRTOS|main\.h)|#define'`。

### B. 固件构建
- `dart-fw` 下 `cmake --build --preset debug -j 1` 零错、模块零新警告；`LauncherHardware` 增成员会改 `sizeof(DartLauncher)`，确认 `app_main.cpp.obj`、`launcher_hw.cpp.obj`、`tunable_params.cpp.obj`、`tension_aim.cpp.obj` 重编；记录 RAM/FLASH 与 5o 基线（RAM `35576 B`/FLASH `259396 B`）对比、`DevC.bin`/ELF SHA-256 与字节数。
- 不跑 `xrobot setup`/`gen`；不改 YAML。

### C. 审查
- reviewer 独立复跑主机测试/依赖检查/构建，重点审：力方向符号、软限位夹取、门控是否可能抢流程或在已上膛时动 pitch、日志 ≤64 B、无防御性代码、未改安全/流程/遥测。
- 审查 `APPROVED` 后才交烧录（用户做）。

### D. 台架/实车验收（见 3.5）
- 16.2 m 档收敛 ±2 N、无震荡；`停止` 立即不再动；15 m 到限位安全停；四发流程不变；`fault=0`。

## 六、风险与需人工确认

1. **15 m 可能不可达**（软限位 95 mm）：A 版默认「到限位即停并提示」，不硬压、不改软限位。若实测差得多，需机械/挂点调整，属另一任务。
2. **映射表只是占位**：16.2 m 与 21.4/22.4 m 口径不同，今晚必须统一「1.4 m 高靶心 + 37° + 卷尺水平距离」；曲线拟合在数据之后单独做，A 版不宣称标定。
3. **控制方向**：目标力增大 → pitch 减小（`0.27 N/mm` 经验）；首次台架若发现符号反，立即停（到限位保护兜底），回滚参数 47=0 后修常数/符号再试。
4. **静态力 ≠ 上膛后受力**：控制器只在未上膛（`latch==Released`）且手动 Aim 组空闲时动作；上膛后读数变化属正常，不做闭环。
5. **双端差 3~4 N**：今晚控制两端均值；曲线拟合后若要按单端/中值控制，另议（本任务留 `measured` 单一路径，便于以后替换）。
6. **RAM-only 参数**：复位回 0（关闭），需重新应用；持久化默认值另立项。
7. **今晚并行采集**：闭环本身会改变可复现条件，数据表要记「目标力/到位力/pitch」，避免把调节中的中间值当成发射值。

## 七、与 planner B 版对比时要重点核对的点
- 闭环放固件（A 版）还是 DartStudio 上位机（依赖 50 Hz 遥测、丢包/延迟）更合适今晚快速迭代；
- 控制量取两端均值，还是今日先按单端、以后再定；
- 增量位置步进 vs 把「距离→pitch 位置」直接做前馈 + 力修正的混合方案；
- 是否允许闭环在自动模式空闲时也保持（A 版只手动 Aim 组）；
- 门控是否要更保守（例如必须 `darts==0` 才能动 pitch）；
- 参数编号 47/48 与 5p 潜在占用冲突的处理；
- DartStudio 滑条是否需要「下发前二次确认」以及 15 m 不可达的界面表达。

# 任务 5j 定稿方案：四发半自动/连发换弹闭环 + 故障/超时蜂鸣器报警

- **日期**：2026-12-15
- **状态**：已规划（A/B 对比完成，待实施）
- **任务号**：5j
- **对应事项**：Orca item 26（[四发连发能力完善与闭环](item:26)）
- **方案来源**：综合 [5j-proposal-main.md](5j-proposal-main.md)（A 版，主对话）与 [5j-proposal-planner.md](5j-proposal-planner.md)（B 版，planner）并纳入用户最新要求
- **目标工作副本**：
  - 模块目录：`C:\Users\Lenovo\Desktop\XROBOT\dart-fw\Modules\local\DartLauncher`（分支 `snapshot/local-working-copy`，保留现有 5d / 重装标定 / 5f / 5g / 5h / `Retreating` 限流修复 / 5i 未提交改动）
  - 固件目录：`C:\Users\Lenovo\Desktop\XROBOT\dart-fw`（分支 `dart-launcher`）
  - **严禁运行 `xrobot setup` / `xrobot setup --update`，严禁改动 `xrobot.lock`**

---

## 一、问题根因与用户最新要求

### 1.1 已确认根因
1. **半自动发射两发后不换弹的主因**：四发满装（`ResetFull()`：发射座 + 磁铁 + 右镖座 + 左镖座）下，第 1、2 发分别使用发射座和磁铁预持镖，不触发去镖座取镖；第 2 发打完后才**首次**摆臂去右侧镖座（`+46.7°`）取第 3 发。`launch_sequence.cpp` 中 6 处自动换弹/预取/待命摆臂步骤仍硬编码 `kArmTimeout = 3 s`（手动取镖试运行已放宽为 `kFetchArmTimeout = 6 s`），实车摆臂爬坡叠加约 `0.45 N·m` 静摩擦与终点加推窗口（`0.3 s + 1.0 s`）触发 `SafetyFault::Timeout`（`步骤超时`），且 `Fail()` 覆盖 `label_` 导致串口看不到具体失败步骤名；同时 `ExpandLoad()` 取镖后先回 `0°`，下一步 `LoadSteps()` 又从 `0°` 起步到 `+2.5°`，增加重静摩擦二次起步。
   - **对 19:00:33 实车日志 `darts=2, latch=2, arm=13.10°, fault=步骤超时` 的精确还原**：第 2 发解锁后 `latch=Released(2)`、`Flight` 后 `seated=false` 且 `darts=2`（余右/左镖座）；`Action::Reload` → `ExpandLoad()` 首次调用 `FetchSteps(+1, ...)`，在第 5 步 `Grip(+1)` 后至 `LoadSteps()` 前 12 步 `latch` 保持 `2`。`Fail(Timeout)` 调用 `StopMotors` 后摆臂断力重力下坠，在重力力矩与摩擦作用下停在约 `10°~20°` 的静止区（`13.10°` 是断力滑落后的位置，并非触发瞬间）；`label_` 被覆写为 `"步骤超时"` 掩盖了真实失败步骤。
2. **4 发打空后无不断电重置满装库存入口**：`Remaining() == 0` 后只能断电重启恢复；且若此前连发流程在 `PrefetchGrip` 后故障/取消，残留的 `prefetch_held_side_` 不会随 `ReleaseFetch()` 清零，重置后可能误触发 `LiftPrefetch()`。
3. **3c 比赛接管下 `auto_cock` 只空上膛不换弹**：`launcher_hw.cpp:394-397` 统一调用 `Cock(false)` → `CommandCock()`，第 2~4 发无法换弹装填，形成 `Latched && !Seated` 死锁。
4. **`prepare_request` / `salvo` 入口缺空弹与门控提示，且 `README.md` 仍为两发/拆除摆臂旧描述**。
5. **停机无声音提示（用户最新要求）**：“把那个该死的超时检测给我删了，要么就是超时后就蜂鸣器响，不然我机器突然停了，我都不知道为啥”。
   - **采纳方案**：**不删除超时检测**（A、B 一致：超时承担滑块防顶死烧机、GM6020 卡滞防热失控、未标定舵机兜底、电磁铁释放窗一致性、3c 比赛 `MatchFlow::Recover()` 自动复位前提、瞄准步骤兜底等 6 条安全职责）；改为：
     - 把自动摆臂超时放宽到 `kFetchArmTimeout`（6 s），消除正常取镖误报；
     - 任意流程/安全故障（含 `SafetyFault::Timeout`）触发时通过板载蜂鸣器（`pwm_tim4_ch3`）**非阻塞**间歇鸣叫报警；
     - 故障上升沿立即打印故障原因、失败步骤名（`FaultStep()`）及断力前状态快照，监控每秒打印 `Dart fail_step=...`。

---

## 二、方案对比与采纳

| 编号 | 分歧/议题 | A 版（主对话） | B 版（planner） | 采纳结论与理由 |
|---|---|---|---|---|
| D1 | 自动摆臂超时放宽方式 | 指定 `launch_sequence.cpp` 6 处自动摆臂步骤改用 `kFetchArmTimeout`（6 s），`dart_params.hpp` 不变 | 统一全部 `Action::Arm` 步骤为 `kFetchArmTimeout`（6 s），保留 `kArmTimeout` 常量不动 | **采纳 B 版（细化 A）**：核查并确保全部 7 处 `Action::Arm` 步骤统一 6 s（`FetchTestSteps` 已用 `kFetchArmTimeout`，其余 6 处逐处确认修改）；`dart_params.hpp` 中 `kArmTimeout = 3` 保持不变，避免破坏 `host_test.cpp:334` 的 `kFetchArmTimeout > kArmTimeout` 断言。 |
| D2 | `ExpandLoad()` 取镖后摆臂落点 | `ExpandLoad()` 调 `FetchSteps(side, Radians(2.5))` 直回 `+2.5°`，步骤名区分 `"取镖：摆回 +2.5°"`；`ExpandPrefetch`/`LiftPrefetch` 调用点保持 0°/待命位不变 | 同 A 版 | **一致采纳**：消除 `0° → +2.5°` 静摩擦二次起步，且不破坏 `host_test.cpp` 88 步 `TestSequence`。 |
| D3 | 超时检测去留与用户诉求 | 保留超时检测，放宽摆臂超时 + 蜂鸣器 + 失败步骤名/日志 | 同 A 版，并给出 6 条不可删除超时的硬依据（滑块防顶死烧机、GM6020 热失控、未标定舵机兜底、`MatchFlow::Recover()` 自动复位前提、电磁铁释放窗一致性、瞄准步骤兜底） | **一致采纳并采纳 B 版依据**：保留超时检测不删除；用户“超时后蜂鸣器响”的诉求通过非阻塞蜂鸣器报警满足。 |
| D4 | 故障瞬态日志与监控输出 | `last_seq_fault_` 边沿检测 + 3 条短日志（故障/失败步/`d/l/a/st/t`），`OnMonitor` 打印 `Dart fail_step` | 用 `prev_fault_` 捕获任意 `state_.fault` 上升沿，3 条 ≤64 B 日志并含摆臂目标角 `tg=%.1f`，`OnMonitor` 在 `/Dart step` 后打印 `Dart fail_step=%s` | **采纳 B 版**：任意故障（含安全故障与流程故障）上升沿均记录；日志格式用 `d=%d l=%d a=%.1f tg=%.1f st=%d t=%.0f`（数值+ASCII 严格 < 64 B），确保在 1 kHz Tick 同拍、摆臂下坠前捕获。 |
| D5 | 不断电重置 4 发库存的残留状态清理 | 仅调用 `sequence_.ReleaseFetch()` | 新增 `LaunchSequence::ClearReloadState()`，同步清零 `fetch_holding_`、`fetch_held_side_`、`prefetch_held_side_`、`prefetch_supported_side_` | **采纳 B 版**：防止 `PrefetchGrip` 后故障/取消残留 `prefetch_held_side_` 导致重置满装后误触发 `LiftPrefetch()`；重置时调用 `inventory_.ResetFull(); sequence_.ClearReloadState();`。 |
| D6 | `reset_inventory` 手势触发与隔离 | 自动档拨轮负向 2 s 单拍 `reset_inventory`，`Takeover()` 与 `AutoHomeStart()` 清零，运行期 `any_homing` 屏蔽 | 同 A 版，明确在 `AutoHomeStart()` 的 Idle 入口与等待分支两处都清零 | **一致采纳（按 B 明确两分支）**：`Takeover()` 及 `AutoHomeStart()` 两分支均清零 `reset_inventory`。 |
| D7 | 3c 比赛接管第 2~4 发换弹 | 不改 `MatchFlow::InMatch()`，在 `launcher_hw.cpp` 的 `command_.auto_cock` 分支按 `kReloadInstalled && !inventory_.Seated() && inventory_.Remaining() > 0` 分流调用 `sequence_.CommandLoad()` | 修复 `launcher_hw.cpp` 同上，并建议另改 `MatchFlow::InMatch()`：当 `cocked && !seated && darts > 0 && remaining > cutoff` 发 `auto_cock` | **采纳 A 版，不改 `InMatch()`**：现有 `TestMatchRequests` 明确断言 `Latched && !seated && darts>0` 时“no dart on the launcher means no shot”（10 拍内零请求），改 `InMatch()` 会破坏既有回归；正常 3c 四发路径发射后为 `Released && !seated`，由 `launcher_hw` 的 `auto_cock` 调 `CommandLoad()` 即可完成 4 发闭环。B 提出的赛前误空上膛（`Latched && !seated`）异常态记录为已知边界，不在本次改动（避免扩大回归面）。 |
| D8 | `Settlement` 期间正在执行 `CommandLoad()` 的保护 | 保持 `MatchFlow` 不改 | 指出 `CommandLoad()` 未置 `cocking_`，结算时会被 `Settlement` 取消，可能留下滑块托持未锁止发射机构 | **采纳 B 版加固**：`LaunchSequence::CommandLoad()` 成功入队后置 `cocking_ = true`（使 `Cocking()` 覆盖装填/换弹流程）；`Settlement` 沿用“跑着的上膛/装填不取消，锁住后再退膛”的既有逻辑。现有主机单测无冲突。 |
| D9 | 蜂鸣器触发策略与音量/音型 | 任意 `state_.fault != None` 一律间歇鸣叫；1500 Hz、0.005F、200/300 ms | 提示台架 USB 调试上电常驻 `RemoteOffline/MotorOffline` 会长鸣；建议仅在系统就绪过一次或流程/锁存故障时响；占空比 0.005F 是否够响、是否区分音型待确认 | **采纳 B 版推荐策略**：增加 `ever_ready_` 门控——上电后首次进入 `state_.fault == None`（遥控在线+电机在线+无故障）置真；已就绪后任意故障（含 `RemoteOffline/MotorOffline/Timeout`）均鸣叫直到故障清除；从未就绪前仅非离线类故障触发，避免纯 USB 台架调试被启动离线故障持续扰民。音型默认 1500 Hz / 0.005F / 200 ms 响 300 ms 停（与 `BuzzerAlarm` 一致）；`BuzzerPattern` 保留可调构造参数以便后续调整音量/音型。 |
| D10 | `User/xrobot_main.hpp` 更新方式 | 允许按 5i 方式离线生成/等效手动更新 | 用 `xrobot gen -c User/RobotConfig/artisans_dart.yaml` 自动生成，严禁手改、严禁 `xrobot setup` | **折中采纳**：优先执行 `xrobot gen -c User/RobotConfig/artisans_dart.yaml`（不改 `xrobot.lock`）；若因既有 `xrobot.lock`（`e17b490`）与本地模块 HEAD 漂移被拒，则按任务 5i 同款离线生成或等效手动更新 `User/xrobot_main.hpp`（核对形参/实参顺序），**严禁** `xrobot setup` / `xrobot setup --update` 和修改 `xrobot.lock`。 |
| D11 | 固件构建命令与校验 | `cmake --build --preset debug -j 1`，确认 `app_main.cpp.obj` 重编并记录 SHA-256 | `cmake --build --preset debug`（未限 `-j 1`） | **采纳 A 版**：Windows Ninja 并发偶发 `libxr.a`/`.obj` 截断，必须 `-j 1`；因对象尺寸变化必须确认 `app_main.cpp.obj` 及改动文件重编，并记录 RAM/FLASH 与 `DevC.elf` SHA-256；同时回归 `hx711_port_test.exe`。 |
| D12 | `README.md` 同步范围 | 更新四发操作、重置手势、6 s 超时、蜂鸣器与 `fail_step` | 额外更新接线表蜂鸣器行、装配开关表、最新标定参数（推杆 `TIM1_CH1`、`2500/1522/1463/1575 µs` 方向 `-1`、`kLoadPosition=-0.15760 m`、`kFetchLeft=-38.4°`、`kFetchRight=46.7°`）、3c 四发闭环说明 | **采纳 B 版完整清单**：一次同步到位，避免文档继续误导。 |

---

## 三、阶段划分与改动文件清单

> 所有源码路径位于 `C:\Users\Lenovo\Desktop\XROBOT\dart-fw\Modules\local\DartLauncher\`。

### 阶段 1：`LaunchSequence` 超时统一、取镖直回 `+2.5°`、故障步骤留存与状态清理
1. **`src/launch_sequence.hpp`**
   - 新增公有只读接口：`const char *FaultStep() const { return fault_step_; }`
   - 新增公有方法：`void ClearReloadState();`（重置 `fetch_holding_`、`fetch_held_side_`、`prefetch_held_side_`、`prefetch_supported_side_`）
   - 新增私有成员：`const char *fault_step_ = "无";`
2. **`src/launch_sequence.cpp`**
   - `Reset()`：增加 `fault_step_ = "无";`
   - `Fail(SafetyFault fault)`：在清空 `has_current_` 和覆写 `label_ = Safety::Message(fault)` **之前**保存 `fault_step_ = has_current_ ? current_.name : label_;`
   - `ClearReloadState()` 实现：`fetch_holding_ = false; fetch_held_side_ = 0; prefetch_held_side_ = 0; prefetch_supported_side_ = 0;`
   - 核查并统一全部 `Action::Arm` 步骤超时为 `kFetchArmTimeout`（6 s）：
     - `LoadSteps()`（约 259 行）：`"装填：摆臂回 +2.5°"`（`kArmTimeout` → `kFetchArmTimeout`）
     - `FetchSteps()`（约 311 行）：`"取镖：摆到右侧/左侧镖座"`（`kArmTimeout` → `kFetchArmTimeout`）
     - `FetchSteps()`（约 317 行）：`park == 0` 时 `"取镖：摆回 0°"`；`fabs(park - Radians(2.5)) < 1e-6` 时 `"取镖：摆回 +2.5°"`；其余 `"取镖：摆到待命位"`（`kArmTimeout` → `kFetchArmTimeout`）
     - `LiftPrefetch()`（约 328 行）：`"取镖：摆到待命位" / "取镖：摆回 0°"`（`kArmTimeout` → `kFetchArmTimeout`）
     - `ExpandPrefetch()`（约 415 行）：`"取镖：摆到右侧/左侧镖座"`（`kArmTimeout` → `kFetchArmTimeout`）
     - `ExpandStandby()`（约 438 行）：`"发射：吸着的镖摆开"`（`kArmTimeout` → `kFetchArmTimeout`）
     - `FetchTestSteps()`（约 296 行）已为 `kFetchArmTimeout`，确认保持
   - `ExpandLoad()`（约 397 行）：将 `FetchSteps(side, 0);` 改为 `FetchSteps(side, Radians(2.5));`（`ExpandPrefetch` 和 `LiftPrefetch` 调用点不变）。
   - `CommandLoad()`：成功 `Append` 后置 `cocking_ = true;`（`Cocking()` 覆盖装填流程，供 `MatchFlow::Settlement` 不中途取消装填）。

### 阶段 2：`ModeLogic` / `MatchFlow` 新增 `reset_inventory` 单拍事件与隔离
3. **`src/mode_logic.hpp`**：`ModeCommand` 新增 `bool reset_inventory = false;`
4. **`src/mode_logic.cpp`**：自动模式下 `direction != 0` 达到 `kHomeWheelTime` 且 `!wheel_sent_` 时：
   - `out.prepare_request = direction > 0;`
   - `out.reset_inventory = direction < 0;`
   - 保持 `wheel_sent_ = true`，切模式/回中/反向清零逻辑不变。
5. **`src/match_flow.cpp`**
   - `Takeover()`：`c.reset_inventory = false;`
   - `AutoHomeStart()`：`Idle` 进入分支与等待/进行中分支两处均清零 `c.reset_inventory = false;`

### 阶段 3：新增纯逻辑 `BuzzerPattern` 与非阻塞蜂鸣器/诊断/库存/3c/入口门控实现
6. **新增 `src/buzzer_pattern.hpp` / `src/buzzer_pattern.cpp`**（纯 C++17，零 LibXR/HAL 依赖）
   - `class BuzzerPattern`：非阻塞间歇蜂鸣状态机，构造参数默认 `freq_hz = 1500`、`on_ms = 200`、`off_ms = 300`（非法值回落默认）；
   - 接口：`void SetActive(bool active, double now);`、`bool Step(double now);`（返回此刻应输出 PWM 为开/关）、`bool On() const;`、`double Frequency() const;`、`float DutyCycle() const;`（`0.005F`，与 `BuzzerAlarm` 0.5% 占空比一致）、可选 `SetPattern(double freq_hz, double on_ms, double off_ms)`；
   - 激活首拍即拉高鸣叫 `on_ms`，之后按 `on_ms`/`off_ms` 循环；失活立刻关闭；重复激活保持相位；`Step(NaN)` 保持当前状态、时刻回退重置相位。
7. **`src/hw/launcher_hw.hpp`**
   - 构造函数增加尾部参数 `LibXR::PWM &buzzer_pwm`；
   - 新增私有方法 `void UpdateBuzzer(double now);`
   - 新增成员：`LibXR::PWM &buzzer_pwm_;`、`BuzzerPattern buzzer_;`、`bool buzzer_pwm_on_ = false;`、`bool ever_ready_ = false;`、`SafetyFault prev_fault_ = SafetyFault::None;`、`const char *monitor_fault_step_ = "无";`
8. **`DartLauncher.hpp`**
   - 构造函数增加尾部参数 `LibXR::PWM &buzzer_pwm`，透传给 `LauncherHardware`。
9. **`src/hw/launcher_hw.cpp`**
   - 构造初始化列表接收 `buzzer_pwm_`（引用成员，写在初始化列表尾部）；
   - **故障瞬态日志 + 蜂鸣器**（在 `Tick()` `RefreshState(now)` 后调用 `UpdateBuzzer(now)`；`UpdateBuzzer` 在 `Tick()` 末尾、持有 monitor 锁前调用，保证同拍捕获且摆臂尚未下坠）：
     - `const bool fault_active = state_.fault != SafetyFault::None;`
     - 更新 `ever_ready_`：若 `!fault_active`，置 `ever_ready_ = true;`
     - 故障上升沿（`fault_active && prev_fault_ == SafetyFault::None`）时，输出 3 条 ≤ 64 B `XR_LOG_WARN`：
       1. `XR_LOG_WARN("故障:%s", Safety::Message(state_.fault));`
       2. `XR_LOG_WARN("失败步:%s", sequence_.FaultStep());`
       3. `XR_LOG_WARN("d=%d l=%d a=%.1f tg=%.1f st=%d t=%.0f", inventory_.Remaining(), static_cast<int>(state_.latch_state), static_cast<float>(arm_.Axis().Position() * 180 / kPi), static_cast<float>(arm_.Axis().Target() * 180 / kPi), static_cast<int>(arm_stall_.Tripped()), static_cast<float>(arm_.FeedbackTemp()));`
     - 更新 `prev_fault_ = state_.fault;`
     - 蜂鸣器门控：`const bool alarm = fault_active && (ever_ready_ || (state_.fault != SafetyFault::RemoteOffline && state_.fault != SafetyFault::MotorOffline));`
     - `buzzer_.SetActive(alarm, now); const bool on = buzzer_.Step(now);`
     - 仅当 `on != buzzer_pwm_on_` 时写硬件：首次进入 `on==true`（或频率变化）时执行 `buzzer_pwm_.SetConfig({.frequency = static_cast<uint32_t>(buzzer_.Frequency())}); buzzer_pwm_.SetDutyCycle(buzzer_.DutyCycle());` 并 `buzzer_pwm_.Enable()`；`on` 变假调用 `buzzer_pwm_.Disable()`；`buzzer_pwm_on_ = on;`（**惰性单次 SetConfig**，避免 1 kHz 每拍调用 `HAL_TIM_PWM_Init`；**严禁调用阻塞式 `BuzzerAlarm::Play`**）。
   - **监控快照**：持锁保存 `monitor_fault_step_ = sequence_.FaultStep();`；`OnMonitor()` 在 `Dart step=%s\r\n` 后，当 `state.fault != SafetyFault::None && fault_step && fault_step[0] != '\0' && std::strcmp(fault_step, "无") != 0` 时增打 `Dart fail_step=%s\r\n`（需 `<cstring>`，带 `LibXR::Thread::Sleep(20)` 与 `MuteTextMonitor()` 检查，保证 `%s` 非空）。
   - **不断电重置 4 发库存**（在 `state_.fault == SafetyFault::None` 分支中，`!sequence_.Busy()` 时）：
     - `any_homing = Homing(slider_left_.Axis()) || Homing(slider_right_.Axis()) || (kPitchInstalled && Homing(pitch_.Axis())) || (kYawInstalled && Homing(yaw_.Axis())) || (kArmInstalled && Homing(arm_.Axis()));`
     - `if (command_.reset_inventory && !sequence_.Busy() && !command_.match_override && !any_homing)`：
       - `if constexpr (kReloadInstalled) { inventory_.ResetFull(); sequence_.ClearReloadState(); XR_LOG_INFO("库存已重置为4发满装"); } else { XR_LOG_WARN("换弹机构未安装"); }`
   - **3c 比赛 `command_.auto_cock`**（第 394-397 行）：
     - 若 `kReloadInstalled && !inventory_.Seated() && inventory_.Remaining() > 0`：校验 `state_.launch_allowed` / `kLockServoCalibrated` / `kCockEnabled` / `state_.all_homed`，全部通过后 `XR_LOG_INFO("比赛中自动换弹上膛"); sequence_.CommandLoad();`，不通过打对应告警；
     - 否则维持 `XR_LOG_INFO("比赛中自动上膛"); Cock(false);`。
   - **`prepare_request` / `salvo` 门控与告警**（第 426-468 行）：
     - `prepare_request`：`kReloadInstalled && inventory_.Remaining() <= 0` 时 `XR_LOG_WARN("无余镖，自动档拨轮下2s重置4发");` 不入队；
     - `salvo`：依次检查 `!state_.launch_allowed`（`"当前阶段不许发射"`）、`!kReloadInstalled`（`"换弹机构未安装"`）、`!kLockServoCalibrated`（`"锁止舵机未标定"`）、`!kCockEnabled`（`"上膛未开放"`）、`!state_.all_homed`（`"轴未全部回零，拒绝连发"`）、`inventory_.Remaining() <= 0`（`"无余镖，自动档拨轮下2s重置4发"`），通过则 `sequence_.CommandSalvo(inventory_.Remaining())`。

### 阶段 4：配置、生成入口文件与文档同步
10. **`C:\Users\Lenovo\Desktop\XROBOT\dart-fw\User\RobotConfig\artisans_dart.yaml`**
    - 在 `local/DartLauncher` 的 `args` 末尾增加 `- buzzer_pwm: pwm_tim4_ch3`（保留既有 `buzzer_alarm` 模块和 `crank_pwm: pwm_tim1_ch1` 等 5i 改动）。
11. **`C:\Users\Lenovo\Desktop\XROBOT\dart-fw\User\xrobot_main.hpp`**
    - **严禁运行 `xrobot setup` / 改动 `xrobot.lock`**；优先 `xrobot gen -c User/RobotConfig/artisans_dart.yaml`；若因既有 lock 漂移被拒，按任务 5i 同款离线生成或等效手动更新：保持 `XRobotMain` 形参一致，`static DartLauncher dart_launcher(...)` 实参末尾增加 `pwm_tim4_ch3`，`XROBOT_MAIN()` 宏形参列表不变，核对形参与实参顺序严格对应。
12. **`Modules/local/DartLauncher/README.md`**
    - 同步：接线表补蜂鸣器（`pwm_tim4_ch3` / TIM4_CH3 / PD14）；装配开关与最新标定值（推杆 `pwm_tim1_ch1`、`2500/1522/1463/1575 µs` 方向 `-1`、`kLoadPosition=-0.15760 m`、`kFetchLeft=-38.4°`、`kFetchRight=46.7°`）；四发半自动/全自动操作；自动档拨轮下 2 s 不断电重置 4 发；3c 比赛四发换弹闭环；6 s 摆臂超时、故障/超时非阻塞蜂鸣器与 `fail_step` / 故障瞬态日志说明。

### 阶段 5：主机单元测试（`test/host_test.cpp`）
13. 新增 `TestFiveJ()` 并在 `main()` 中调用：
    - **`BuzzerPattern` 状态机**：初始静音；`SetActive(true, t0)` 首拍立即 on；在 `on_ms`/`on_ms+off_ms` 边界准确翻转；重复激活不重置相位、失活立刻关闭；非法构造参数回落默认；`Step(NaN)`/时间回退安全处理。
    - **4 发慢摆臂回归**：模拟摆臂每次移动耗时 4.0 s（3 s < t < 6 s），验证 4 发半自动（`CommandLoad` + 4 次 `CommandFireAndReload`）和 4 发全自动（`CommandSalvo(4)`）全流程无故障完成、`Shots()==4`、`Remaining()==0`；并验证 `ExpandLoad` 路径摆臂直接到 `Radians(2.5)`。
    - **超 6 s 超时 + `FaultStep()`**：分别注入摆臂卡死在 `"取镖：摆到右侧镖座"` 与 `"装填：摆臂回 +2.5°"`，验证 3 s 时不误超时、超过 `kFetchArmTimeout` 报 `Timeout` 且 `StepName()=="步骤超时"`、`FaultStep()` 准确保留原步骤名；`Reset()` 后 `FaultStep()=="无"`。
    - **`ClearReloadState()` 与重置满装**：模拟连发在 `PrefetchGrip` 后故障中止（`prefetch_held_side_ != 0`），`Reset()` + `inventory_.ResetFull()` + `ClearReloadState()` 后再跑 4 发半自动/连发正常、不误触发 `LiftPrefetch()`。
    - **`reset_inventory` 手势与隔离**：自动档拨轮负向 2 s 单拍触发 `reset_inventory`（不触发 `prepare_request`），长按不重复，切模式清零，`auto_enabled=false` 不触发；`MatchFlow::Takeover()` 与 `AutoHomeStart()` Idle/等待两分支均清零 `reset_inventory`。
    - **3c 比赛 4 发闭环集成**：`MatchRig` 风格测试用 `ResetFull()`，`auto_cock` 对 `!seated` 走 `CommandLoad()`、`seated` 走 `CommandCock()`，`fire` 走 `CommandSalvo(1)`，验证闸门开启后 4 发依次发射完毕、`Remaining()==0`、无故障；验证中途一次 `Timeout` + 遥控离线时 `MatchFlow::Recover()` 自动复位继续完成；验证 `Latched && !seated && darts>0` 现有语义不被破坏。
    - **空余镖与 `CommandLoad` 的 `Cocking()`**：4 发打空后 `CommandSalvo(0)` 拒绝且无故障；`CommandLoad()` 后 `Cocking()==true`（供 Settlement 保护）。

---

## 四、边界与硬约束

1. **严禁**运行 `xrobot setup` / `xrobot setup --update`，严禁改动 `xrobot.lock`。
2. **不改动** `src/dart_params.hpp` 中机械标定脉宽/角度/`kArmTimeout`/6020 堵转限流与热降额参数（`kArmCurrentCap=2.0A`、`kArmBoostCurrent=1.2A`、`kArmStallTime=2.0s`、`50~65°C` 降额至 `0.85A` 等全部不变）。
3. **不放松安全红线**：上电 `latch_state = Unknown`、`SliderMustHold`、`LockOpenAllowed`、`FireBlocker`、`FirePreparationBlocker`、`MagnetGuard` 3 s 限时、R50 非比赛阶段禁上膛/发射均不变。
4. `src/` 纯逻辑（含新增 `buzzer_pattern.{hpp,cpp}`）零 LibXR/STM32/CMSIS/FreeRTOS/`main.h`/`#define` 依赖。
5. **不烧录、不 `git push`、不开 PR**；保留既有 5d~5i 未提交改动及 `Referee` 3c 本地补丁。

---

## 五、验证命令与验收标准

1. **离线主机单测与纯逻辑依赖检查**（`C:\Users\Lenovo\Desktop\XROBOT\dart-fw\Modules\local\DartLauncher`）：
   ```powershell
   $env:PATH = "C:\Users\Lenovo\AppData\Local\Programs\Webots\msys64\mingw64\bin;" + $env:PATH
   $src = (Get-ChildItem src\*.cpp).FullName
   g++ -std=c++17 -Wall -Wextra -Werror -O1 -Isrc test\host_test.cpp $src -o build-host\host_test.exe
   if ($?) { .\build-host\host_test.exe }
   Select-String -Path src\*.hpp, src\*.cpp -Pattern '#include\s*[<"](libxr|stm32|cmsis|FreeRTOS|main\.h)|#define'
   ```
   - 验收：`-Wall -Wextra -Werror` 零警告，全量 PASS（含 `TestFiveJ()`），纯逻辑依赖检查零输出。
2. **HX711 驱动桩测试**（不回归）：
   ```powershell
   g++ -std=c++17 -Wall -Wextra -Werror -O1 -Itest/hx711_stubs -Isrc/hw test\hx711_port_test.cpp src\hw\hx711_port.cpp -o build-host\hx711_port_test.exe
   if ($?) { .\build-host\hx711_port_test.exe }
   ```
3. **固件构建与哈希**（`C:\Users\Lenovo\Desktop\XROBOT\dart-fw`）：
   ```powershell
   cmake --build --preset debug -j 1
   certutil -hashfile build\debug\DevC.elf SHA256
   ```
   - 验收：零错误、模块文件零新增警告；因 `DartLauncher`/`LauncherHardware`/`LaunchSequence`/`ModeCommand` 对象尺寸变化，必须确认 `app_main.cpp.obj` 及全部改动 `.obj` 重编；记录 RAM/FLASH 与 `DevC.elf` SHA-256；`git status` 确认未丢失既有 5d~5i 改动及 `Referee` 3c 补丁。
4. **独立审查**：worker 自测通过后提交 `bot:reviewer` 独立审查（`worker ↔ reviewer` 闭环），取得 `VERDICT: APPROVED` 后回报主对话。

---

## 六、风险点与需人工确认处

1. **蜂鸣器策略已默认**：`ever_ready_` 门控（就绪后任意故障包括 `RemoteOffline/MotorOffline/Timeout` 均间歇鸣叫直到清除；从未就绪前仅非离线类故障响，避免纯 USB 台架调试被离线故障持续扰民）。若用户希望“上电插 USB 调试也一律响”或“仅超时响”，可后续调整条件。
2. **蜂鸣器音量/音型**：默认沿用 `BuzzerAlarm` 的 `1500 Hz`、`0.005F` 占空比、`200 ms` 响 / `300 ms` 停；若赛场嘈杂偏小或需用不同节拍区分 `Timeout`，后续改 `BuzzerPattern` 构造参数即可（本次可保持统一音型）。
3. **`ArmAt()` 判据暂不修改**：`LauncherHardware::ArmAt()` 的 `|Velocity()| < Radians(1)` 与 `HoldPosition()` 回弹死锁是 B 版指出的潜在阈值疑点；本轮先借 `fail_step` + 故障瞬态日志（`a=` 实际角与 `tg=` 目标角）抓实车证据，不盲改阈值。
4. **`kMatchCockCutoff = 40 s` 余量待实车核对**：第 3、4 发 `FetchSteps + LoadSteps` 实车耗时可能达 25~35 s，需实车确认 40 s 截止线是否足够。
5. **不断电重置库存前提**：执行自动档拨轮下 2 s 重置前，操作手须按四发位（发射座、磁铁、右镖座、左镖座）手动摆好实体飞镖，避免软件库存与实体错位。
6. **烧录安全前提**：烧录会复位断力，烧录前须确认机构已退膛解除储能、滑块未托持未锁住发射机构、人员远离运动区。

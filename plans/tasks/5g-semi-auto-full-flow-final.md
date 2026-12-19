# 任务 5g 定稿方案：半自动全流程（一键归零上膛 + 手动发射后自动换弹上膛）

- **状态**：已实现并完成主机测试（1534740 checks PASS）与固件编译（`DevC.elf` SHA-256 `23958f26d1c4e780b0a6690184e5f6345d77a87e0d4ab730020b587e963a7c75`），待实车烧录验收
- **日期**：2026-12-05
- **任务号**：5g
- **目标工作副本**：`C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher`（分支 `snapshot/local-working-copy`，基于当前已通过 5f 审查的本地工作副本增量实施）
- **方案来源**：综合 [5g-proposal-main.md](5g-proposal-main.md)（A 版）与 [5g-proposal-planner.md](5g-proposal-planner.md)（B 版）

---

## 一、方案对比与采纳

| 编号 | 分歧点 | A 版（主对话） | B 版（planner） | 采纳结论与理由 |
|---|---|---|---|---|
| D1 | 一键“自动归零 + 上膛”的遥控器手势 | 复用自动模式左拨杆 `中 → 下`（覆盖原 `salvo`） | 自动模式（右拨杆上）下新增**拨轮往上保持 2 s** 触发单拍 `prepare_request`；保留左拨杆 `中 → 下` 原全自动连发 `salvo` | **采纳 B 版**：复用手动模式“拨轮往上 2 s 回零”的既有习惯且自带 2 s 防误触；与 `中 → 上`（发射）、`中 → 下`（全自动连发）完全正交，4f 既有单测与全自动连发零破坏。 |
| D2 | `MatchFlow` 归零协调与 3c 比赛隔离 | 不改 `MatchFlow` | 扩展 `AutoHomeStart` 支持 `AutoHomeGoal { None, Salvo, Prepare }` 双目标；`Takeover()` 清零 `prepare_request`；`RefuseLaunch()` 拒绝非允许阶段的 `prepare_request` 并置 `cock_refused` | **采纳 B 版**：配合 D1 实现 `Aim → Slider` 顺序自动归零后直通上膛，且严格满足 R50 比赛阶段隔离。 |
| D3 | `ExpandLoad()` 已锁住但滑块未回停靠位 | 若 `!io_.SliderAt(kSliderPark, ...)` 则补一步 `上膛：滑块回位`（与 `ExpandCock()` 一致） | `Seated && Latched` 直接返回 | **采纳 A 版**：确保一键准备结束后一定满足 `FireBlocker` 的滑块停靠条件，不因滑块未完全回位而发射被拒。 |
| D4 | 3c 比赛接管（`match_override == true`）下 `command_.fire` 的行为 | 仅 `!command_.match_override` 走 `CommandFireAndReload()`，比赛接管保持 `CommandSalvo(1)` | `kReloadInstalled` 无条件走 `CommandFireAndReload()` | **采纳 A 版**：比赛中由 `MatchFlow::InMatch` 统一控制残局退膛与上膛截止（`kMatchCockCutoff`），避免发完后在残局强制换弹上膛。 |
| D5 | 开机初始库存配置 | 新增 `ResetThree()` 并建议默认 3 发 | 保持当前 `ResetSeatedLeft()`（2 发）不变 | **用户已确认 4 发满装**：`launcher_hw.cpp:181-185` 中 `kReloadInstalled == true` 改为 `inventory_.ResetFull()`（发射座 + 磁铁 + 右镖座 + 左镖座，共 4 发）。 |
| D6 | `Tick()` 中 `prepare_request` 前置安全校验 | 简写直接调 `CommandLoad()` | 校验 `launch_allowed`、`kLockServoCalibrated`、`kCockEnabled`、`all_homed`，未装换弹退回 `CommandCock()` | **采纳 B 版**：与 `Cock()` 安全门槛完全一致。 |

---

## 二、遥控器全流程操作说明（右拨杆拨到上 = 自动模式）

1. **一键自动归零 + 上膛**：右拨杆上、左拨杆中，**拨轮往上推住 2 s** → 未回零的轴自动按“瞄准（pitch+yaw）→ 滑块”顺序归零 → 自动探测/上膛（发射座无镖时自动取镖装填并上膛）→ 停在 **`latch=1`、`seated=1`、`step=空闲`** 待发射状态（**不发射**）。
2. **手动发射 + 自动换弹上膛**：确认靶前安全后，**左拨杆从 `中 → 上`**（发完拨回中）→ 发射当前这 1 发 → 发射出膛后若仍有余镖，**自动取下一发、放镖、锁止确认并回停靠位** → 再次停在 **`latch=1`、`seated=1`、`step=空闲`** 待发射状态。
3. **循环与收尾**：重复“左拨杆 `中 → 上`”逐发发射；最后一发发射完库存归零（`Remaining() == 0`），直接正常结束回 `空闲`，不报 `NoDarts` 故障。
4. **中断与保留功能**：随时拨右拨杆到 `下`（无力暂停）或 `中`（手动取消），滑块受力时按 `SliderMustHold` 原地保持、舵机按 5f 修复冻结原地；左拨杆 `中 → 下` 保留原全自动连发功能。

---

## 三、阶段划分与改动文件清单

### 阶段 1：`ModeLogic` 新增自动模式准备手势（`src/mode_logic.hpp`、`src/mode_logic.cpp`）
- `src/mode_logic.hpp`：`ModeCommand` 新增单拍事件 `bool prepare_request = false;`。
- `src/mode_logic.cpp`：
  - 将拨轮长按计时扩展到 `Mode::Automatic`：切模式（`previous_mode_ != out.mode`）或手动切组（`previous_group_ != out.group`）时重置 `wheel_time_ = 0; wheel_sent_ = false;`。
  - 在 `out.mode == Mode::Automatic` 下，当 `direction > 0`（`r.wheel >= 0.95`）持续 `wheel_time_ >= kHomeWheelTime && !wheel_sent_` 时，置 `out.prepare_request = true; wheel_sent_ = true;`。
  - `Mode::Powerless` 仍清零拨轮状态；`auto_enabled_ == false` 不会进入 `Automatic`，不产生 `prepare_request`。

### 阶段 2：`MatchFlow` 双目标自动归零与 3c 隔离（`src/match_flow.hpp`、`src/match_flow.cpp`）
- `src/match_flow.hpp`：新增私有 `enum class AutoHomeGoal : std::uint8_t { None, Salvo, Prepare };` 与成员 `AutoHomeGoal auto_home_goal_ = AutoHomeGoal::None;`。
- `src/match_flow.cpp`：
  - `Takeover()` 清零 `c.prepare_request = false;`。
  - `RefuseLaunch()` 中若 `c.prepare_request` 为真，则置 `c.prepare_request = false; c.cock_refused = true;`。
  - `RejectAutoHome()` 与 `CancelAutoHome()` 同步重置 `auto_home_goal_ = AutoHomeGoal::None;`。
  - `AutoHomeStart()`：
    - `Idle` 态入口同时接受 `c.salvo` 与 `c.prepare_request`，记录 `goal = c.prepare_request ? AutoHomeGoal::Prepare : AutoHomeGoal::Salvo`。
    - 已全回零且未在回零时直接放行；否则消费 `salvo / fire / prepare_request`，记录 `auto_home_goal_ = goal`，按既有 `Aim → Slider` 顺序归零。
    - 归零等待期间每拍清零 `salvo / fire / prepare_request`；全部回零完成后按 `auto_home_goal_` 单拍输出 `c.prepare_request = true` 或 `c.salvo = true`，随后复位为 `Idle / None`。

### 阶段 3：`LaunchSequence` 发射后自动换弹上膛（`src/launch_sequence.hpp`、`src/launch_sequence.cpp`）
- `src/launch_sequence.hpp`：
  - 新增公有方法 `bool CommandFireAndReload();`。
  - `enum class Action` 新增 `Reload`。
- `src/launch_sequence.cpp`：
  - `ExpandLoad()`：在 `inventory_.Seated() && state.latch_state == LatchState::Latched` 分支，若 `!io_.SliderAt(kSliderPark, kSliderTolerance, kSliderVelocityTolerance)`，前置一步 `{"上膛：滑块回位", Action::Slider, Condition::Parked, kSliderPark, kReturnTimeout}`，再返回。
  - `CommandFireAndReload()`：
    - `if (!Accept()) { return false; }`
    - `const SafetyFault blocker = Safety::FirePreparationBlocker(Snapshot()); if (blocker != SafetyFault::None) { Fail(blocker); return false; }`
    - `FireSteps(false);`
    - `if (fault_ != SafetyFault::None) { return false; }`
    - 追加一步 `{"自动换弹上膛", Action::Reload, Condition::Immediate}`。
  - `Enter()` 处理 `case Action::Reload:`：
    - 若 `inventory_.Remaining() > 0 && !inventory_.Seated()`，调用 `ExpandLoad()`（不调用 `ExpandPrefetch()`，待发时磁铁不悬空挂镖）。
    - 若 `inventory_.Remaining() == 0`，不展开也不报错，本拍 `Condition::Immediate` 直接完成回 `空闲`。
  - 保留 `CommandFire()`、`CommandSalvo(count)` 原有语义不变。

### 阶段 4：硬件适配层接线（`src/hw/launcher_hw.cpp`）
- `Tick()` 在 `command_.fire` 之前响应 `command_.prepare_request && !sequence_.Busy()`：
  - 依次检查 `state_.launch_allowed`、`kLockServoCalibrated`、`kCockEnabled`、`state_.all_homed`，通过后 `kReloadInstalled` 调 `sequence_.CommandLoad()`，否则调 `sequence_.CommandCock()`。
- `Tick()` 中 `command_.fire && !sequence_.Busy()` 分支：
  - `kReloadInstalled && !command_.match_override` 调用 `sequence_.CommandFireAndReload()`；
  - `kReloadInstalled && command_.match_override` 保持 `sequence_.CommandSalvo(1)`；
  - `!kReloadInstalled` 保持 `sequence_.CommandFire()`。
- 初始库存（第 181-185 行）：`kReloadInstalled == true` 改为 `inventory_.ResetFull()`（4 发满装：发射座 + 磁铁 + 右镖座 + 左镖座）。

### 阶段 5：主机单元测试与固件编译验证（`test/host_test.cpp`）
- 新增 `TestSemiAutoFullFlow()` 覆盖：
  1. `ModeLogic`：`Automatic` 下拨轮往上保持 2 s 单拍触发 `prepare_request`，长按不重复，切模式清零，`auto_enabled=false` 不触发。
  2. `MatchFlow`：`prepare_request` 未回零时按 `Aim → Slider` 归零后单拍放行 `prepare_request`（不出 `salvo`）；已回零直通；3c 非发射阶段拒绝并置 `cock_refused`；`InMatch` 接管清零 `prepare_request`。
  3. `LaunchSequence`：
     - 两发（`ResetSeatedLeft()`）与四发（`ResetFull()`）完整闭环：`CommandLoad()` 准备停在 `Latched` + `kSliderPark` → 每次 `CommandFireAndReload()` 发射 1 发并自动换弹上膛停在待发态 → 最后一发打完 `Remaining() == 0, Fault() == None, !Busy()`。
     - `ExpandLoad()` 在已锁住但滑块未回位时自动补回位。
     - 未回零/未上膛直接 `CommandFireAndReload()` 被 `FirePreparationBlocker` 拦截报错。

---

## 四、边界与硬约束

1. **严禁**运行 `xrobot setup --update local/DartLauncher`（会覆盖本地 5d + 重装标定 + 5f 改动）。所有修改与单测均直接在 `C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher` 下执行。
2. 不改动 `RMMotor.hpp`、`xrobot.lock`、`tools/dart_studio/` 和机械标定脉宽；不写防御性代码；`src/` 保持零 LibXR/HAL 依赖。
3. 不 `git push`、不开 PR、不烧录。

---

## 五、验收标准与验证命令

1. **主机单测与纯逻辑依赖检查**：
   ```powershell
   $env:PATH = "C:\Users\Lenovo\AppData\Local\Programs\Webots\msys64\mingw64\bin;" + $env:PATH
   Set-Location C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher
   $src = (Get-ChildItem src\*.cpp).FullName
   g++ -std=c++17 -Wall -Wextra -Werror -O1 -Isrc test\host_test.cpp $src -o build-host\host_test.exe
   .\build-host\host_test.exe
   Select-String -Path src\*.hpp, src\*.cpp -Pattern '#include\s*[<"](libxr|stm32|cmsis|FreeRTOS|main\.h)|#define'
   ```
   - 验收：全量 PASS，`-Wall -Wextra -Werror` 零警告，纯逻辑依赖检查无输出。
2. **固件构建**（因 `ModeCommand` / `MatchFlow` 尺寸变化，务必确认 `app_main.cpp.obj` 同步重编）：
   ```powershell
   Set-Location C:\Users\Lenovo\Desktop\xrobot\dart-fw
   cmake --build --preset debug -j 1
   Get-FileHash build\debug\DevC.elf -Algorithm SHA256
   ```
   - 验收：零错误、模块文件零新警告，确认 `app_main.cpp.obj` 重编并回报 `DevC.elf` SHA-256。

---

## 六、风险点与需人工确认处

1. **手势与装弹数（均已确认）**：
   - 自动模式（右拨杆上）：拨轮往上 2 s = 一键自动归零并上膛；左拨杆 `中 → 上` = 手动发射并自动换弹上膛；左拨杆 `中 → 下` = 保留全自动连发；开机默认 **4 发满装 `ResetFull()`**（第 1 发发射座、第 2 发磁铁、第 3 发右镖座、第 4 发左镖座）。
2. **热保护提醒**：任务 5f 已撤回摆臂堵转放宽，连续多发换弹时请留意串口 6020 `temp=` 与 `stall=` 状态。

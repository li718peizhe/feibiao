# 任务 5h 定稿方案：重启后锁止未知解耦与按需补回零

- **日期**：2026-12-14
- **状态**：已完成离线验证（待实车验收）
- **离线验证结果（2026-12-14）**：
  - 主机测试：`g++ -std=c++17 -Wall -Wextra -Werror -O1` 零警告通过，`1534760 checks PASS`（含 `TestFiveH()` 5 组用例）；纯逻辑依赖检查零输出。
  - 固件构建：`cmake --build --preset debug -j 1` 零错误零新增警告，确认 `launch_sequence.cpp.obj`、`launcher_hw.cpp.obj`、`app_main.cpp.obj` 均已重编；RAM `26.97%`（`35344 B`）/ FLASH `23.57%`（`247164 B`）。
  - 固件 SHA-256：`021968c18fdbe83e8fc1d75a873591f4dd084d80e7c6c326f2cb3a33f7c3fc4e`（`dart-fw/build/debug/DevC.elf`）。
  - 独立审查：`reviewer` 第 1 轮审查结论 `APPROVED`（4 项核对要点均符合要求）。
  - 覆盖边界说明：`src/hw/launcher_hw.cpp` 适配层（`Cock` 分流/日志与 `StartHome` 按需补回零）由固件编译检查覆盖，未进入主机单测，须在实车验收时逐项核对。
- **对应事项**：Orca item 22
- **依据方案**：
  - A 版（主对话）：`plans/tasks/5h-proposal-main.md`
  - B 版（`planner`）：`plans/tasks/5h-proposal-planner.md`
- **工作副本**：`C:\Users\Lenovo\Desktop\XROBOT\dart-fw\Modules\local\DartLauncher`（保留现有 5d / 重装标定 / 5f / 5g 未提交改动，**严禁运行 `xrobot setup --update`**）
- **目标**：解开重启后 `latch=0`（`Unknown`）与 `home=1/1/0/1/1`（仅 `pitch` 未回零）形成的循环卡点——使仅动双滑块与锁止舵机的**独立探测**和**退膛**只要求 `slider_homed`，不再被未回零的 `pitch`/`yaw`/`arm` 拦截，同时保证独立探测判为 `Released` 时安全慢回停靠位而绝不越权上膛；并将瞄准组及 4k 联动回零改为**补回零优先**，存在未回零轴/组时只补未回零对象，不重启已回零的 `yaw` 或滑块。

---

## 1. 方案对比与采纳

| 分歧点 | A 版（主对话） | B 版（`planner`） | 采纳结论与理由 |
|---|---|---|---|
| **`CommandProbe()` / `CommandDecock()` 入口是否校验 `slider_homed`** | 仅在 `Tick()` 校验 `slider_homed`，入口不拦截 | 入口显式校验 `io_.State().slider_homed`，不满足直接返回 `false` 不入队，且 `Tick()` 仍保留运行期校验 | **采纳 B 版**。入口直接拒绝可避免滑块未回零时误入队并在第一拍锁存 `SafetyFault::NotHomed`（免去额外无力 1 s 复位）；`Tick()` 仍留运行期兜底防中途丢零点。 |
| **`Unknown && !all_homed` 独立探测是否检查 `launch_allowed`** | 不检查 `launch_allowed`（只探测不上膛） | 保留 `!state_.launch_allowed` 拦截，仅 `decock=true`（已确认 `Latched` 退膛）不受阶段限制 | **采纳 B 版**。与 `MatchFlow::RefuseLaunch`（`match_flow.cpp:68-71`）在非允许阶段拦截 `latch != Latched` 的 `cock_request` 保持严格一致，不绕过 R50；未接裁判系统时 `launch_allowed` 恒为真，不影响台架/调试。 |
| **适配层 `Cock()` 拒绝日志粒度** | 区分退膛 / 探测 / 上膛方向，打印缺失轴简码（`sl/sr/pi/ya/ar`）与当前 `latch` 值，避免统称“拒绝上膛” | 分级打印“滑块未回零，拒绝退膛/探测”，未列出具体未回零轴 | **采纳 A 版（结合 B 版简洁分级）**。控制在 `XR_LOG_WARN` 64 字节上限内，明确区分动作方向、未回零轴和 `latch` 状态，解决原日志误导问题。 |
| **是否修改 `MatchFlow::Settlement`** | 提议评估结算退膛改为仅等 `m.slider_homed` | 不改动 `MatchFlow`，保持最小修改面 | **采纳 B 版**。`StartHome(Aim)` 改为补回零优先后，自动回零已不会重启已回零的 `yaw`；不扩大 `MatchFlow` 回归面。 |
| **工作副本同步与构建方式** | 仅在 `dart-fw/Modules/local/DartLauncher` 增量修改，严禁 `xrobot setup --update`；强调 `probing_` 改变 `sizeof(DartLauncher)`，须用 `cmake --build --preset debug -j 1` 并确认 `app_main.cpp.obj` 重编；同步更新 `README.md` | 写了“同步模块并执行 `cmake --build --preset debug`”，未提示禁止 `xrobot setup --update` 及 `-j 1` / `app_main.cpp.obj` | **采纳 A 版**。严防覆盖当前工作副本中 5d/重装标定/5f/5g 未提交改动，并规避 Windows 下 Ninja 并发截断与 5c 曾出现的对象尺寸失配 HardFault。 |
| **共识核心设计** | 独立 `CommandProbe()` + `probing_`；`Released` 时开爪 + `Action::Rise` 慢回 `kSliderPark`；`Tick()` 对 `decocking_ \|\| probing_` 仅查 `slider_homed`；`StartHome(Aim)` 与 `home_aim && home_slider` 补回零优先 | 与 A 版完全一致 | **一致采纳**。 |

---

## 2. 阶段划分与改动文件

> 所有代码路径均位于 `C:\Users\Lenovo\Desktop\XROBOT\dart-fw\Modules\local\DartLauncher\`。按既有约定，涉及 `LaunchSequence` 状态机改动，**定稿经用户确认后由主对话直接实施，不派发 worker**。

### 阶段 1：纯逻辑层解耦（`LaunchSequence`）
1. **`src/launch_sequence.hpp`**：
   - 新增 `bool CommandProbe();`（仅当 `Accept() && io_.State().slider_homed && io_.State().latch_state == LatchState::Unknown` 时接受，压入探测步并置位 `probing_ = true`）。
   - 新增查询接口 `bool Probing() const { return probing_ && Busy(); }` 与成员变量 `bool probing_ = false;`。
2. **`src/launch_sequence.cpp`**：
   - `Cancel()`、`Fail()` 及 `Tick()` 队列自然结束时清零 `probing_ = false`。
   - `CommandDecock()`：入口条件补齐 `io_.State().slider_homed`，即 `if (!Accept() || !io_.State().slider_homed || io_.State().latch_state != LatchState::Latched) { return false; }`。
   - 新增 `CommandProbe()` 实现：校验 `Accept() && io_.State().slider_homed && io_.State().latch_state == LatchState::Unknown`，压入 `Step{"探测", Action::Probe, Condition::Probe, kProbePosition, kProbeTimeout}`，设置 `probing_ = added`。
   - `Condition::Probe` 收口（`launch_sequence.cpp:644-647`）：
     - 判为 `LatchState::Latched`：保持原逻辑（记录 `Latched` 与 `latch_record_`，前插 `{"探测：滑块回位", Action::Slider, Condition::Parked, kSliderPark, kReturnTimeout}`）。
     - 判为 `LatchState::Released`：
       - 若 `probing_` 为真（独立探测）：前插两步——① `{"探测：张开夹爪", Action::Lock, Condition::Lock, kLockOpen, kServoTimeout}`，② `{"探测：滑块慢慢回位", Action::Rise, Condition::Parked, kSliderPark, kDecockTimeout}`（按 `kLoadRiseSpeed` 慢升回停靠位，绝不继续上膛）。
       - 若 `probing_` 为假（`ExpandCock` 路径）：保持原单步 `探测：张开夹爪`，继续后续上膛。
   - `Tick()` 回零检查（`launch_sequence.cpp:751`）：
     - `fetch_test_`：沿用不查 `all_homed`；
     - `decocking_ || probing_`：只要求 `state.slider_homed`（不满足报 `SafetyFault::NotHomed`）；
     - 其余流程（上膛、装填、发射、连发）：仍严格要求 `state.all_homed`。

### 阶段 2：适配层分级校验与补回零优先（`LauncherHardware`）
3. **`src/hw/launcher_hw.hpp`**：
   - 更新 `Cock(bool decock)` 注释，反映退膛 / 独立探测 / 上膛三类前提。
4. **`src/hw/launcher_hw.cpp`**：
   - **`Cock(bool decock)`（`launcher_hw.cpp:938-959`）**：
     - 保留 `kLockServoCalibrated`、`kCockEnabled` 编译期检查。
     - `decock == true`（退膛）：仅校验 `state_.slider_homed`；未回零时打 `XR_LOG_WARN("滑块未回零，拒绝退膛")`，否则打 `XR_LOG_INFO("退膛")` 并调 `sequence_.CommandDecock()`。
     - `!decock && state_.latch_state == LatchState::Unknown && !state_.all_homed`（未全回零下的未知态探测）：
       - 若 `!state_.slider_homed`：打 `XR_LOG_WARN("滑块未回零，拒绝探测")`；
       - 否则若 `!state_.launch_allowed`：打 `XR_LOG_WARN("当前阶段不许上膛")`；
       - 否则打 `XR_LOG_INFO("未全回零，仅探测锁止状态")` 并调 `sequence_.CommandProbe()`。
     - 其余情况（正式上膛：`Unknown && all_homed` 或 `Released`）：
       - 若 `!state_.all_homed`：组装缺失轴短标记（如 `sl/sr/pi/ya/ar`）与 `latch` 值，打印不超过 64 字节的 `XR_LOG_WARN`（如 `"未回零(%s) latch=%d 拒上膛"`）；
       - 若 `!state_.launch_allowed`：打 `XR_LOG_WARN("当前阶段不许上膛")`；
       - 否则调 `sequence_.CommandCock()`。
   - **`StartHome(ManualGroup::Aim, now)`（`launcher_hw.cpp:998-1001`）**：
     - 计算 `need_yaw = kYawInstalled && !yaw_.Axis().Homed()`、`need_pitch = kPitchInstalled && !pitch_.Axis().Homed()`。
     - 若 `need_yaw || need_pitch`：仅对未回零轴调用 `StartHome()`。
     - 若均已回零（`!need_yaw && !need_pitch`）：同时重启已安装的 `yaw` 与 `pitch`（保留全回零后手动重标定能力）。
   - **组合回零分支 `command_.home_aim && command_.home_slider`（`launcher_hw.cpp:347-355`）**：
     - 计算 `aim_need = (kPitchInstalled && !pitch_.Axis().Homed()) || (kYawInstalled && !yaw_.Axis().Homed())`、`slider_need = kSliderInstalled && !state_.slider_homed`。
     - 若 `aim_need || slider_need`：只对未回零的组调用 `StartHome()`，不打扰已回零的组。
     - 若两组均已回零：沿用 4k 原行为同时启动两组重回零（滑块组仍受 `SliderMustHold` 拦截）。
   - 注：`BuildParamGate()` 中 `gate.busy = sequence_.Busy()` 已涵盖 `probing_`，探测期间在线调参自动保持锁定；`ManualGroup::Slider` 仍保持双滑块同步启动与 `SliderMustHold` 保护。

### 阶段 3：主机单元测试与文档同步
5. **`test/host_test.cpp`**：
   - 新增测试覆盖：
     1. `all_homed=false, slider_homed=true, latch=Unknown` 下 `CommandProbe()` 判为 `Latched` → 滑块回停靠位、记录 `Latched`、`Probing()==false`，随后 `CommandDecock()` 在 `all_homed=false` 下完整跑通 4 步退膛至 `Released`；
     2. `all_homed=false, slider_homed=true, latch=Unknown` 下 `CommandProbe()` 判为 `Released` → 开夹爪后经 `Action::Rise`（`kLoadRiseSpeed`）慢回 `kSliderPark`，全程不触发 `Press`/`Lock(kLockClosed)` 上膛；
     3. `slider_homed=false` 时 `CommandProbe()` 与 `CommandDecock()` 返回 `false` 且不入队、不置故障；探测/退膛运行中若 `slider_homed` 变 `false`，`Tick()` 报 `SafetyFault::NotHomed`；
     4. `all_homed=false, slider_homed=true` 下 `CommandCock()` 与 `CommandFire()` 仍报 `NotHomed`（禁止未全回零上膛或发射）；
     5. `CommandProbe()` 中途 `Cancel()` 后 `Probing()` 归零且 `SliderMustHold` 保持有效。
6. **`README.md`**：
   - 更新遥控/重启恢复说明：写明未全回零但滑块已回零时滑块组反向拨轮仅执行锁止探测与退膛，以及瞄准组/联动回零优先补未回零轴的行为。

### 阶段 4：离线验证与固件构建
1. 主机测试（`dart-fw/Modules/local/DartLauncher`）：
   ```powershell
   $env:PATH = "C:\Users\Lenovo\AppData\Local\Programs\Webots\msys64\mingw64\bin;" + $env:PATH
   $src = (Get-ChildItem src\*.cpp).FullName
   g++ -std=c++17 -Wall -Wextra -Werror -O1 -Isrc test\host_test.cpp $src -o build-host\host_test.exe
   .\build-host\host_test.exe
   Select-String -Path src\*.hpp, src\*.cpp -Pattern '#include\s*[<"](libxr|stm32|cmsis|FreeRTOS|main\.h)|#define'
   ```
2. 固件构建（`C:\Users\Lenovo\Desktop\XROBOT\dart-fw`）：
   ```powershell
   cmake --build --preset debug -j 1
   Get-FileHash build\debug\DevC.elf -Algorithm SHA256
   ```
   - 核对构建输出包含 `app_main.cpp.obj` 重编（因 `LaunchSequence` 新增 `probing_` 成员影响 `sizeof(DartLauncher)`），零新增警告。

---

## 3. 验收标准

1. **离线回归**：`host_test.exe` 在 `-Wall -Wextra -Werror` 下零警告编译并全量通过（含新增 5h 全部用例）；纯逻辑依赖检查零输出。
2. **固件构建**：`cmake --build --preset debug -j 1` 零错误、模块文件零新增警告，确认 `app_main.cpp.obj` 已重编并记录新 `DevC.elf` SHA-256。
3. **安全红线不变**：
   - 上电 `latch_state` 仍为 `Unknown`，不读掉电前缓存；
   - `SliderMustHold`、`LockOpenAllowed`、`FireBlocker`、`FirePreparationBlocker` 逻辑未放松；
   - 未全回零时严禁上膛、装填、发射；
   - 适配层测试覆盖边界（`launcher_hw.cpp` 不进主机单测）在验收报告中如实标明，不以纯逻辑单测替代实车验证。
4. **实车验收项（烧录后现场逐项核对）**：
   - `home=1/1/0/1/1, latch=0`（机械已上膛）：滑块组拨轮反向 2 s → 正常探测并识别 `latch=1` 回停靠位；再次反向 2 s → 在 `pitch` 仍未回零下完成退膛至 `latch=2`；
   - `home=1/1/0/1/1, latch=0`（机械未上膛）：滑块组拨轮反向 2 s → 探测识别 `latch=2` 后开爪并慢速升回停靠位，不继续上膛；
   - `home=1/1/0/1/1` 下瞄准组拨轮正向 2 s → 仅 `pitch` 回零，`yaw` 与滑块不重启；完成后 `home=1/1/1/1/1`；
   - `home=1/1/1/1/1` 且非托持态下瞄准组拨轮正向 2 s → 仍可整组重回零；`SliderMustHold` 成立时滑块回零仍被拒绝。

---

## 4. 风险点与需人工确认处

1. **现场安全前提（必须先确认）**：如当前车体仍处于重启后疑似上膛状态，**在烧录新固件前必须先由现场人员按安全规程确认机械已解除储能、滑块未托持未锁住发射机构**（烧录复位会使电机失力）。
2. **工作副本与当前板载 ELF 差异**：`handoff.md` 已记录 `dart-fw/Modules/local/DartLauncher` 存在 5d / 重装标定 / 5f / 5g 及三发默认库存 `32a5016` 未提交改动。本次 5h 将在该副本上增量修改并重编 `DevC.elf`，请确认按此副本继续。
3. **交互习惯确认**：未全回零且 `latch=0` 时，第一次反向拨轮仅做探测（若判为 `Latched` 则回停靠位变为 `latch=1`，需第二次反向拨轮才执行退膛），避免一次手势在未知状态下连续动作；请确认该“先探测、确认后再退膛”的两段式交互符合你的预期。

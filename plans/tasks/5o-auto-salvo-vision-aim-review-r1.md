# 任务 5o 独立审查报告（轮次 1）

**VERDICT: APPROVED**

- **审查日期**：2026-12-23
- **审查对象**：
  - 定稿：`C:\Users\Lenovo\Desktop\xrobot\plans\tasks\5o-auto-salvo-vision-aim-final.md`
  - 模块仓库：`C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher`
  - 分支：`snapshot/local-working-copy`
  - 基线 HEAD：`c9d8eb7`（5n 热修）
  - 实现提交：`731573c213efd8f7078dc3c7b5aa05e2bff0553d`（`Enable vision yaw aim before automatic shots`，父提交 `c9d8eb7`）
  - 工作区状态：模块仓库 `git status --porcelain` 为空，HEAD = `731573c`；`origin`（`C:\Users\Lenovo\Desktop\xrobot\xrobot-local\DartLauncher`）无任何 ref 指向 `731573c`，未 push、未同步 xrobot-local。
- **审查方式**：只读审查 + 独立复跑主机测试、依赖检查、固件构建与产物核对；未修改任何源码/测试/配置/handoff，未提交、未推送、未烧录，未运行 `xrobot setup` / `xrobot gen`。

---

## 一、独立复跑命令与结果

### 1. 主机测试与 HX711（模块根目录）

```powershell
$env:PATH = "C:\Users\Lenovo\AppData\Local\Programs\Webots\msys64\mingw64\bin;" + $env:PATH
$src = (Get-ChildItem src\*.cpp).FullName
g++ -std=c++17 -Wall -Wextra -Werror -O1 -Isrc test\host_test.cpp $src -o build-host\host_test.exe
.\build-host\host_test.exe
.\build-host\hx711_port_test.exe
```

结果：
- `g++` 零错误、零警告（`-Wall -Wextra -Werror` 通过）。
- `PASS: 1535058 checks`
- `PASS: 2193 HX711 checks`

> 检查数独立核对：在系统临时目录用 `git archive c9d8eb7` 解出基线源码，同样命令编译运行基线 `host_test.exe` 得 `PASS: 1534997 checks`。本次净增 **61** 项检查（`TestFiveO()` 内 57 个静态 `Check(` 调用，其中 `check_no_vision_aiming` lambda 被调用 5 次而非 1 次，故运行期 +4，共 61）。任务说明/worker 记录写的是“基线 1535009、新增 49 项”；实际基线为 1534997、新增 61 项，**最终总数 1535058 与要求一致**。见 P2-1。

### 2. 纯逻辑依赖检查（模块根目录）

```powershell
Select-String -Path src\*.hpp, src\*.cpp -Pattern '#include\s*[<"](libxr|stm32|cmsis|FreeRTOS|main\.h)|#define'
```

结果：**零输出**（`src/` 未引入 LibXR/HAL/FreeRTOS/`main.h`，无新增 `#define`）。

### 3. 固件构建（`dart-fw` 根目录）

```powershell
cmake --build --preset debug -j 1
```

结果：
- 输出 `[0/2] Re-checking globbed directories...`、`[1/2] Checking that the generated XRobot entry is up to date`，`EXIT=0`；未出现沙箱挂住现象（无需提升权限重试）。
- 因 worker 已按当前源码构建且产物时间为 19:25（晚于源码 19:00:51 的修改时间），本次为无待办构建（no-op），ELF 未被改动；`DevC.elf` 仍为 19:25:40.962 版本。即独立确认构建图一致、无编译/链接错误，worker 记录的四对象重编可由时间戳复核（见下）。

### 4. 产物核对

- `build\debug\DevC.elf`：大小 `9726920 B`，时间 `2026-12-23 19:25:40.962`
- SHA-256（`certutil -hashfile build\debug\DevC.elf SHA256`）：
  `2242eb49d8d1b16038dfbdde79599c560a05e1e73083672cf84f77dfa5c8331e`
  —— 与 worker 自测记录完全一致。
- `size`（msys64 `size.exe` 与 STM32CubeIDE `arm-none-eabi-size.exe` 结果相同）：
  `text 258832 / data 552 / bss 100560 / dec 359944`
- `DevC.bin` 大小 `259396 B`（对应 FLASH 占用 259396 B）；RAM 占用由段数据核算为 `data 552 + .bss 0x68d0(26832) + ._user_heap_stack 0x2000(8192) = 35576 B`，与 worker 记录 `RAM 35576 B / FLASH 259396 B` 一致。
- 对照 worker 记录的 5n 值（`RAM 35568 B / FLASH 258284 B`）：RAM +8 B（`LauncherHardware` 新增两个 bool 及对齐/相关 bss 增长）、FLASH +1112 B（`VisionAiming`/`Condition::Aimed`/`done` 逻辑与日志/测试无关的运行代码增长）。5n 基线固件本轮未重新构建，此对照仅采信 worker 记录（见“未验收项”）。
- 本次重编对象（时间戳均晚于本次源码修改时间 `2026-12-23 19:00:51`，早于提交时间 `19:26:06`，证明是本次改动后的构建产物）：

| 对象 | 大小 | 修改时间 |
|---|---:|---|
| `...\User\app_main.cpp.obj` | 2225148 | 2026-12-23 19:25:39.121 |
| `...\src\hw\launcher_hw.cpp.obj` | 4447648 | 2026-12-23 19:25:09.913 |
| `...\src\launch_sequence.cpp.obj` | 207936 | 2026-12-23 19:25:26.758 |
| `...\src\vision_aim.cpp.obj` | 132060 | 2026-12-23 19:25:34.010 |

### 5. 提交范围与 diff 核对（模块根目录）

```powershell
git show --stat 731573c213efd8f7078dc3c7b5aa05e2bff0553d
git status --porcelain
git diff c9d8eb7..731573c --stat
git diff --check c9d8eb7..731573c
```

结果：
- 仅改动 10 个授权文件：`README.md`、`src/dart_params.hpp`、`src/hw/launcher_hw.cpp`、`src/hw/launcher_hw.hpp`、`src/launch_sequence.cpp`、`src/launch_sequence.hpp`、`src/launcher_io.hpp`、`src/vision_aim.cpp`、`src/vision_aim.hpp`、`test/host_test.cpp`（+714 / -9）。
- 未触碰 `src/safety.*`、`match_flow.*`、`mode_logic.*`、`motor_axis.*`、`tunable_params.*`、`host_protocol.*`、`hw/host_port.*`、`vision_frame.*`、`User/**`、`xrobot.lock`、`tools/**`、任何 YAML、DartStudio/BIAO；未改 `plans/**`。
- `git diff --check` 退出码 0、无空白错误输出；`git status --porcelain` 为空。
- 备注：固件仓根目录（`dart-fw`）存在**任务 5o 之前遗留**的未提交改动 `M User/RobotConfig/artisans_dart.yaml`（2026-11-26 提交的 `e4f6f98` 之后的本地修改）和未跟踪的 `build-4g-final.log`（2026-11-24）。它们不在本次提交中，与本任务无关；建议后续提交时勿混入 5o（不影响本审查通过，见 P2-4）。

---

## 二、逐项审查发现

### P0（阻断）
无。

### P1（需修改后才可通过）
无。

### P2（观察/建议，不阻断通过）

1. **P2-1 检查数说明偏差（仅记录，不影响代码）**
   - 位置：`test/host_test.cpp:7829` `TestFiveO()`；任务说明“基线 1535009，新增 49 项”。
   - 复现：独立编译基线 `c9d8eb7` 得 `1534997`；新提交得 `1535058`，差值为 `61`（57 个 `Check(` 静态调用 + `check_no_vision_aiming` lambda 5 次调用相对 1 次的 +4）。要求的最终值 `1535058` 正确。
   - 建议：后续汇总文档时把 5n 基线/新增检查数修正为 `1534997 / +61`；无需改代码。
2. **P2-2 `vision_aim_ready_` 额外包含 `!allow` 回退分支（定稿未逐字写明，但合理）**
   - 位置：`src/hw/launcher_hw.cpp:836` `vision_aim_ready_ = auto_aiming && (!allow || out.done);`，`src/vision_aim.cpp:42-47`（`!allow` 时提前返回 `out.done=false`）。
   - 说明：当视觉门控 `allow=false`（急停/故障/未回零/遥控离线且非比赛接管/离开手动拍等）时不等待视觉、立即视为就绪，符合“视觉永不阻止发射/不阻塞流程”的安全边界，避免不可用视觉时每次白等 5 s。属实现细节的合理补强，未改变安全/流程语义；无需修改，建议在后续文档或注释中明确。
3. **P2-3 超时日志边沿判据的细节（行为正确）**
   - 位置：`src/hw/launcher_hw.cpp:832-837`。
   - 说明：`prev_auto_aiming_ && !auto_aiming && !prev_ready && sequence_.Busy()` 只在“上一拍视觉运行窗口开启且未就绪、本拍关闭、流程仍忙”时打印一次 39 B 日志。若 `elapsed_` 恰好在某拍跨过 5.0 s 且该拍流程同时推进到下一步，日志会延迟一拍在 `Unlock` 阶段打印一次；仍属超时边沿且只打一次，不会误报正常就绪（`prev_ready` 为真）或取消复位（`Busy()` 为假）。无重复/误触发风险，无需修改。
4. **P2-4 固件仓根目录存在与 5o 无关的遗留脏文件**
   - `dart-fw` 根目录 `git status --porcelain` 显示 ` M User/RobotConfig/artisans_dart.yaml` 与 `?? build-4g-final.log`，时间/内容均来自 5o 之前（commit `e4f6f98` 2026-11-26 与 2026-11-24 日志）。本次模块提交未包含它们；提醒后续不要将 YAML 改动混入 5o 提交/构建基线，不属于本次实现缺陷。

### 逐项核对（全部通过）

1. **`src/dart_params.hpp:202-204`**：仅新增两个 `constexpr` 纯常量 `kVisionAutoAimTimeout = 5.0`、`kVisionAimUnavailableGraceMs = 300`；无新增 `ParamId`，未改 `SchemaHash`（`ComputeSchemaHash`/参数表未动），`ParamId 45 VisionYawGain` 仍可写 0 冻结视觉。
2. **`src/vision_aim.hpp` / `src/vision_aim.cpp`**：
   - `VisionAimOutput` 增 `bool done`（hpp:30-32）；`VisionAim` 增 `unavailable_ms_`（hpp:53），`Reset()` 清零（cpp:19）。
   - `unavailable_ms_` 在 `Update()` 中按 `!online || !has_target || dir_sign_mismatch` 累加 `dt`，否则清零（cpp:52-56）；`out.done = state_ == Hold || gain == 0.0 || !online || unavailable_ms_ >= kVisionAimUnavailableGraceMs`（cpp:186-187）。
   - 语义核对：`Hold`（含 `|avg|≤tol && dir!=0`、3 步放弃、软限位放弃、8 s 未停稳放弃）→ true；`gain==0` / `!online` 立即 true；在线但 `!has_target` 或 `dir_sign_mismatch` 连续 ≥300 ms 才 true，恢复有效目标后清零重新计时；`WaitSettle/WaitDelay/Collect` 为 false；原 5 状态转移、`aligned_`、`event`、`set_target` 未改（diff 仅新增上述 8 行逻辑）。
3. **`src/launcher_io.hpp:22-23`**：新增默认 `virtual bool VisionAimReady() const { return true; }`；既有 `FakeIo` 及无视觉实现保持兼容不阻塞。
4. **`src/launch_sequence.hpp:57-58` / `src/launch_sequence.cpp:10-12,742-743`**：`VisionAiming()` = `has_current_ && current_.action == Action::Aim && elapsed_ < kVisionAutoAimTimeout`；`Condition::Aimed` = `io_.Aimed() && (elapsed_ >= kVisionAutoAimTimeout || io_.VisionAimReady())`；`FireSteps()` 与 88 步步骤名等未改（diff 仅此两处）。
5. **`src/hw/launcher_hw.hpp:58,109-110` / `src/hw/launcher_hw.cpp:814,819,832-837`**：
   - 门控仅新增 `automatic && sequence_.VisionAiming()` 分支，保留 `!sequence_.Busy()`；
   - 刷新 `vision_aim_ready_` / `prev_auto_aiming_`，覆写 `VisionAimReady()`；
   - 超时边沿单条 `XR_LOG_INFO("自动视觉超时，按当前位发射")`，13 个中文字符 = 39 B ≤ 64 B；
   - 未改 `Aimed()` / `FireBlocker` / `Safety` / `SliderMustHold` / `LockOpenAllowed` 语义；视觉 `done` 未接入任何 `SafetyFault` 赋值。
6. **`test/host_test.cpp` `TestFiveO()`（7829 起）**：真实驱动 `VisionAim` 与 `LaunchSequence`（非空断言），覆盖：
   - `done` 边界：WaitSettle/WaitDelay/Collect=false；Hold（对齐/`|avg|≤tol && dir!=0`）、3 步放弃、软限位、8 s 未停稳=true；`gain=0`/离线立即 true 且离线持续 true；`!has_target` 与 `dir_sign_mismatch` <300 ms=false、≥300 ms=true、恢复清零后重新累计（`TestFiveO` 内 `done` 边界用例）；
   - `CommandSalvo(4)`：每发进入 `Action::Aim`、发间 0.22°（<0.30° 再捕获滞环）被每发拉回，4 次解锁均在 `Hold` 且误差 ≤ 容差，`Shots()==4`、`Fault()==None`；
   - `CommandFire()`、`CommandFireAndReload()`、比赛模式 `CommandSalvo(1)` 均等待视觉修正到 `Hold` 再解锁；
   - 回退用例：离线立即、无目标 0.3 s、符号矛盾 0.3 s、`gain=0` 立即、3 次放弃、软限位放弃、5 s 超时（约 4.90 s 下发唯一 `RampTo`、5.0 s 后无新目标、等电机停稳约 6.5 s 解锁）全部完成发射且 `Fault()==None`，无 `NotAimed`/`Timeout`；
   - 比赛闸门在 `Action::Aim` 中途关闭 → `Fault()==GateClosed`、`unlocks==0`、`Shots()==0`；
   - `CommandCock/Load/Decock/Probe/FetchTest` 全程 `VisionAiming()==false` 且视觉状态保持 `Disabled`；
   - 既有 88 步步骤名与 `TestFiveM()` 等回归零改动（测试 diff 为纯新增 627 行 + 注册 1 行），全套 `host_test` 通过。
   - 文件编码已核对为合法 UTF-8，无 U+FFFD 替换字符，中文注释完整。
7. **`README.md`**：新增“自动发射前视觉 yaw 对中（任务 5o）”章节及流程/比赛说明，覆盖四条自动发射路径、运行窗口、5 s 超时、300 ms 宽限、回退矩阵、39 B 日志、门控变化、台架/实车验收与安全注意事项，与代码一致。
8. **安全与边界**：
   - 视觉 `done` 只影响 `Condition::Aimed` 的“等待结束”，发射仍要求 `io_.Aimed()` 物理停稳（超时后继续等电机走完）；视觉不产生 `SafetyFault`、不阻止发射；
   - 比赛关闸仍由既有 `FireBlocker` 拦 `GateClosed`（测试验证未解锁、未发射）；
   - 每发进入 `Aim` 前在 Standby/Load/Prefetch/Unlock/Flight 期间 `VisionAiming()==false` → 视觉 `Reset()` 回 `WaitSettle`，不受上一发 `Hold` 的 0.30° 滞环屏蔽（0.22° 发间漂移测试验证）；
   - 手动 Aim 门控仍为 `!sequence_.Busy()` 路径，行为不变；
   - 未运行 `xrobot setup/gen`，未改动生成文件与 YAML。
9. **规范**：`src/` diff 无新增动态分配、异常、RTTI、宏、日志超长或防御性分支；新增布尔字段/常量/虚函数与 `VisionAim` 原有命名风格一致；`out.done` 计算为纯逻辑无早期返回遗漏（`!allow` 早退时 `done=false`，由适配层 `!allow` 兜底）；中文注释风格与周围一致。

---

## 三、未验收项与风险（不影响代码审查通过）

- 未烧录、未做台架空发/fake_vision/真实 BIAO 四发连发与实车 50 Hz `telemetry.jsonl` 验收，属定稿阶段 3/D 的后续用户工作，不作为本次审查失败理由。
- 5n 基线固件（RAM/FLASH 对照值）本轮未重新构建，仅采信 worker 记录；本轮实测的 5o 产物数值与 SHA-256 已独立复现一致。
- 真实 BIAO 在发射瞬间的断流/低 FPS 行为、5 s 超时与 300 ms 宽限的实际体感、比赛闸门尾段触发 `GateClosed` 的概率需台架/实车确认（定稿风险 1/2/4/5 已列明，属后续现场微调项）。
- 固件仓根目录的遗留脏文件（见 P2-4）不属于 5o 提交，但需注意后续提交卫生。

---

VERDICT: APPROVED

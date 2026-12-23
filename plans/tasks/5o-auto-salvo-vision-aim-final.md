# 任务 5o 最终方案：自动模式发射前接入视觉 yaw 对中（四发连射/单发/比赛）

- **状态**：已实施（模块提交 `731573c213efd8f7078dc3c7b5aa05e2bff0553d`；主机测试 1535058 checks PASS、hx711 2193 PASS、纯逻辑依赖零输出、debug 构建通过、reviewer 第 1 轮 `APPROVED`；待用户烧录 + 台架/实车验收）
- **日期**：2026-12-23
- **需求来源**：用户 2026-12-23 反馈自动四发连射发间 yaw 偏了但每发前视觉没有自动修正；要求启动 5o 任务接入自动视觉对中
- **基线工作副本**：`C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher`（分支 `snapshot/local-working-copy`，HEAD `c9d8eb7`，5n 热修）
- **A 版**：`plans/tasks/5o-auto-salvo-vision-aim-proposal-main.md`；**B 版**：`plans/tasks/5o-auto-salvo-vision-aim-proposal-planner.md`；本文件为合稿定稿。

## 一、方案对比与采纳

| # | 分歧点 | A 版（主对话） | B 版（planner） | 采纳与理由 |
|---:|---|---|---|---|
| 1 | 视觉等待放在哪里 | 扩展 `Condition::Aimed` 为 `io_.Aimed() && io_.VisionAimReady()`；新增 `LauncherIo::VisionAimReady()` 默认 true | 同样扩展 `LauncherIo::VisionAimReady()` + `Condition::Aimed`，但 `VisionAimReady` 取 `LauncherHardware` 缓存的 `vision_aim_ready_`，由 `VisionAimOutput.done` 产生 | **采纳 B**：判断逻辑留在纯逻辑状态机 `VisionAim`，主机测试可直接驱动；适配层只缓存一个 bool，避免在 `Done()` 里取时间/快照 |
| 2 | 就位/结束判据 | `Aligned() || WithinTolerance() || GaveUp()`；新增两个访问器与 `within_tolerance_` 标志；`direction!=0` 但在容差内也放行 | `VisionAimOutput.done = (state == Hold) || gain==0 || !online || (无目标/符号矛盾连续≥300ms)`；进 `Hold` 即本轮视觉结束（`|avg|≤tol` 无论 direction），不额外等 BIAO 1 s `direction==0` | **采纳 B**：`Hold` 已在 3 帧 `|avg|≤0.15°` 后停止动 yaw，语义等价且改动更小；同样解决 BIAO 0.115°~0.15° 阈值缝隙（A 的 WithinTolerance 目标一致） |
| 3 | 无目标/符号矛盾/离线回退 | 在线有目标但无目标或符号矛盾立即 ready；离线立即 ready | `!online`、`gain==0` 立即 done；在线但 `!has_target`/`dir_sign_mismatch` 连续满 `kVisionAimUnavailableGraceMs=300 ms` 才 done | **采纳 B**：BIAO 发射瞬间/低 FPS 时帧流会短暂闪断，A 的“单帧即放行”会过早跳过修正；300 ms 宽限兼顾抗抖与不白等 |
| 4 | 超时与收口 | 不新增视觉等待超时，依赖 `VisionAim` 内部 3 步/8 s give_up 与外部 `kAimTimeout=20 s`；不阻塞的前提依赖 give_up/离线等 | 新增 `kVisionAutoAimTimeout=5.0 s`：`LaunchSequence::VisionAiming()` 仅在 `Action::Aim && elapsed_<5 s` 为真；5 s 后停止新 `RampTo`、`Condition::Aimed` 退化为 `io_.Aimed()`（等已下发运动停稳），再进 Unlock；超时边沿打 1 条 39 B 短日志 | **采纳 B**：给每发视觉等待明确上限，避免目标闪烁/抖动把 `Aim` 拖到 20 s 超时或误报故障；超时后仍等电机 `Aimed()`，不会触发 `NotAimed`；`kAimTimeout=20 s` 保留为外层兜底 |
| 5 | 快照/状态传递 | `LauncherHardware` 增加 `VisionSnapshot last_vision_` 缓存，`VisionAimReady()` 内重新按 `last_vision_`+状态判断 | 不缓存整个快照；`UpdateVisionAim()` 每拍把 `out.done` 写入 `vision_aim_ready_`，`VisionAimReady()` 只返回该标志 | **采纳 B**：成员更少、无额外快照拷贝；`UpdateVisionAim()` 先于 `sequence_.Tick()` 的调用顺序下语义清晰 |
| 6 | 允许视觉运行的窗口 | `UpdateVisionAim` 门控增加 `sequence_.Aiming()`（`Action::Aim` 且 Busy） | 增加 `sequence_.VisionAiming()`（仅自动且 `Action::Aim` 且 `elapsed_<5 s`），门控改为 `!sequence_.Busy() || (automatic && sequence_.VisionAiming())` | **采纳 B**：超时后立刻关断视觉，不再发新目标；自动 `Aim` 之外（Load/Prefetch/Standby/Unlock/Flight 等）全部 Reset，每发独立重采，不受 `Hold` 0.30° 再捕获滞环屏蔽 |
| 7 | 适用范围 | 经 `FireSteps` 的 `Action::Aim` 统一接入自动四发连射/自动单发/比赛自动发射 | 同上，并列出无换弹自动单发 `CommandFire()` 也覆盖 | **采纳 B**：四条自动发射路径统一走 `Action::Aim`；手动模式/装填/退膛/回零不含 `Action::Aim`，不受影响 |
| 8 | 新增常量/参数 | 不新增常量；不改参数表 | `dart_params.hpp` 新增 `kVisionAutoAimTimeout=5.0`、`kVisionAimUnavailableGraceMs=300` 两个 `constexpr`；不新增 `ParamId`、不改 `SchemaHash`；在线写 `ParamId 45=0` 仍可冻结视觉 | **采纳 B**：默认值写为纯常量，便于测试与维护；不改调参协议。超时 5.0 s、宽限 300 ms 按 B 推荐值执行，若现场需要再作为后续微调项 |
| 9 | 日志 | 无新增日志 | 超时边沿打印 `自动视觉超时，按当前位发射`（39 B ≤64 B） | **采纳 B**：现场能区分“超时放行”与“视觉已对准”，便于台架/实车核对 |
| 10 | 安全边界 | 不改 Safety/FireBlocker/Aimed/SliderMustHold/LockOpenAllowed/遥测/参数表 | 同左，并明确 `Unlock` 仍以 `io_.Aimed()` 为前提；比赛闸门关闭仍由 `FireBlocker` 拦 `GateClosed` | **一致，采纳**：视觉永不产生 `SafetyFault`、不阻塞流程；`Aimed()` 仍只表达电机物理停稳 |

**其他一致点**：保持 `FireSteps()` 四步结构与 88 步连发步骤名不变；`UpdateVisionAim()` 在 `sequence_.Tick()` 前调用的 1 拍时序需要处理（首拍不能跳过视觉）；不改 `orientation_yaw`、`kLoadAngle`、BIAO、DartStudio、YAML；不运行 `xrobot setup/gen`。

## 二、定稿设计摘要

1. **视觉运行窗口**：`LaunchSequence::VisionAiming()` = `has_current_ && current_.action == Action::Aim && elapsed_ < kVisionAutoAimTimeout`。`LauncherHardware::UpdateVisionAim()` 门控仅新增 `automatic && sequence_.VisionAiming()` 分支（原 `!sequence_.Busy()` 保留给手动/空闲）；其余 5m 门控（yaw 已回零未在回零、无故障/急停、遥控在线或比赛接管、未离开手动拍等）不变。手动 Aim 行为 100% 保持。
2. **等待与结束**：`LaunchSequence::Done()` 的 `Condition::Aimed` 改为 `io_.Aimed() && (elapsed_ >= kVisionAutoAimTimeout || io_.VisionAimReady())`；`VisionAimOutput.done` 由纯逻辑 `VisionAim` 输出：进入 `Hold`（含 `|avg|≤tol`、`direction!=0`、`give_up_`）→ true；`gain==0` 或 `!online` → true；在线但 `!has_target`/`dir_sign_mismatch` 连续 ≥300 ms → true；`WaitSettle/WaitDelay/Collect` 中为 false。`LauncherHardware` 每拍在 `UpdateVisionAim()` 中刷新 `vision_aim_ready_`，并覆写 `VisionAimReady()` 返回它。
3. **超时收口**：`elapsed_ >= 5.0 s` 后 `VisionAiming()` 变 false → 下拍 `Reset()`、不再下发新 `RampTo`；`Aimed` 只等电机把已下发目标走完（`io_.Aimed()`）后进入 `Unlock`；边沿打印 39 B 日志。`FireBlocker` / `Unlock` 原有安全条件不变，不会因视觉产生 `NotAimed` 或 `Timeout`。
4. **每发独立重采**：每发 `FireSteps` 前的 Standby/Load/Prefetch 及发射后的 Unlock/Flight 期间 `auto_aiming=false`，`vision_aim_` 自动 Reset，下一发 Aim 从 `WaitSettle` 重新开始，不受上一发 Hold 的 0.30° 滞环限制。

## 三、阶段划分

1. **阶段 1（worker 实现 + 自测）**：按本定稿改代码、补 `TestFiveO()`、跑主机测试/纯逻辑依赖检查/固件构建并提交；完成后交 reviewer。
2. **阶段 2（reviewer 独立审查）**：按安全红线/规范/验收独立复跑并审 diff；需 `APPROVED`。
3. **阶段 3（用户烧录 + 台架/实车验收）**：用户烧录后先空发/假视觉验证，再真实 BIAO 四发连发与回退项测试，全速遥测核对每发前视觉是否拉回；完成后记录 handoff。

## 四、改动文件清单

- `src/dart_params.hpp`：新增 `kVisionAutoAimTimeout = 5.0`、`kVisionAimUnavailableGraceMs = 300`（纯常量，不新增 `ParamId`）。
- `src/vision_aim.hpp/.cpp`：`VisionAimOutput` 增 `bool done`；`VisionAim` 增 `unavailable_ms_`（Reset 清零、Update 维护）；`out.done` 计算；原 5 状态机转移/`aligned_`/`event`/`set_target` 不改。
- `src/launcher_io.hpp`：新增 `virtual bool VisionAimReady() const { return true; }`。
- `src/launch_sequence.hpp/.cpp`：新增 `VisionAiming()`；`Condition::Aimed` 加 `elapsed_ >= kVisionAutoAimTimeout || io_.VisionAimReady()`；`FireSteps` 步骤与名称不变。
- `src/hw/launcher_hw.hpp/.cpp`：`UpdateVisionAim()` 门控加 `automatic && sequence_.VisionAiming()`、刷新 `vision_aim_ready_`/`prev_auto_aiming_`、超时边沿短日志；覆写 `VisionAimReady()`。
- `test/host_test.cpp`：新增 `TestFiveO()` 并注册，覆盖 B 方案 §5.1 全部用例及既有回归。
- `README.md`：补充自动发射前视觉对中、超时/宽限/回退与台架验收说明。
- **不改**：`src/safety.*`、`src/match_flow.*`、`src/mode_logic.*`、`src/motor_axis.*`、`src/tunable_params.*`、`src/host_protocol.*`、`src/hw/host_port.*`、`src/vision_frame.*`、`User/**`、`xrobot.lock`、`tools/**`、`plans/**`（除本任务文档更新）、任何 YAML。

## 五、验收标准

### A. 主机测试与静态检查（worker + reviewer 独立复跑）
- `host_test.exe` 零错零警告 PASS，含新增 `TestFiveO()`；既有 88 步连发步骤名、`TestFiveM()` 等全部回归通过；`hx711_port_test.exe` PASS `2193`。
- `TestFiveO()` 至少覆盖：① `VisionAimOutput.done`（WaitSettle/WaitDelay/Collect=false；Hold/`|avg|≤tol && dir!=0`/3步放弃/软限位/8s 未停稳=true；gain=0/!online 立即 true；!has_target/dir_sign_mismatch <300ms=false、≥300ms=true）；② `CommandSalvo(4)` 每发都在 `Action::Aim` 等视觉修正到 `Hold` 再解锁，发间 0.22° 偏移（<0.30° 滞环）每发均被拉回；③ `CommandFire()`、`CommandFireAndReload()`、`CommandSalvo(1)`（比赛）均等待；④ 视觉离线/无目标 0.3s/符号矛盾/gain=0/放弃/超时（含 4.9s 下发 RampTo、5.0s 后等电机停稳再解锁、无 NotAimed/Timeout）全部完成发射且 `Fault()==None`；⑤ 比赛闸门在 Aim 步中途关闭 → `GateClosed` 且未解锁；⑥ Cock/Load/Decock/Probe/FetchTest 全程 `VisionAiming()==false`。
- 纯逻辑依赖检查 `Select-String ... '#include ...(libxr|stm32|cmsis|FreeRTOS|main.h)|#define'` 零输出；`src/` 无新增动态分配/异常/RTTI/宏/防御性分支，日志 ≤64 B。
### B. 固件构建
- `cmake --build --preset debug -j 1` 零错、模块零新警告；确认 `app_main.cpp.obj`、`launcher_hw.cpp.obj`、`launch_sequence.cpp.obj`、`vision_aim.cpp.obj` 等同步重编（`LauncherHardware` 成员变化会改 `sizeof(DartLauncher)`）；记录 `build/debug/DevC.elf` SHA-256 与 RAM/FLASH（对照 5n：RAM `35568 B` / FLASH `258284 B`）。不跑 `xrobot setup/gen`。
### C. 审查
- reviewer 独立复跑测试/依赖检查/构建并审 diff，确认未越界改安全/模式/比赛/遥测/参数/YAML，视觉不产生 `SafetyFault`，`Aimed()`/`FireBlocker` 语义不变，`APPROVED`。
### D. 台架与实车验收（用户烧录）
- 安全：烧录/调试前退膛、解除储能、手离机构、前方无人；首次先无镖空发或假视觉；异常随时右拨杆下无力。
- 台架空发 + fake_vision/真实 BIAO：人工偏 yaw 1°~2° 后触发连发/单发，确认每发进入 `瞄准：等 yaw / pitch 到位` 后视觉 `RampTo` 拉回并停稳才解锁；用假视觉在装填/飞行期注入 0.5°~1.0° 发间偏移，确认第 2~4 发每发前自动修正；逐项验证离线/无目标/gain=0/同向软限位/5s 超时回退均无故障发射；比赛模式开闸自动发射与闸门提前关闭拦 `GateClosed`。
- 实车四发连发：50 Hz 记录 `telemetry.jsonl`，确认发间 yaw 偏斜在下一发 `Aim` 步被拉回 `≤0.15°` 后再解锁；全程 `fault=0`、`homed_mask=31`；与 5n 对比发间横向散布收窄。
- 回归：手动 Aim 组 5m 点动/收敛/离线/符号矛盾行为不变；装填/退膛/回零/库存重置不受影响。

## 六、风险与需人工确认处

1. **就位口径**：采用 B 版“进 Hold（3 帧 `|avg|≤0.15°`，不看 BIAO 1 s `direction==0`）即视为视觉结束”，避免 0.115°~0.15° 缝隙卡满 5 s 超时；若坚持必须 `direction==0`，需同步放宽 BIAO 阈值或增大超时——**本次按 B 推荐口径执行，需现场知悉**。
2. **超时 5.0 s / 无目标宽限 300 ms**：按 B 推荐值落为常量；若真实四发中 BIAO FPS 偏低导致修正未完就超时放行，现场可记录后作为后续常量微调项（需重新构建烧录）。**已在最终方案中定为默认值，供现场复核**。
3. **四条自动路径统一启用**：四发连发、半自动单发、无换弹自动单发、3c 比赛自动发射都走 `Action::Aim`；如只想连发启用需额外开关，不采纳。
4. **比赛闸门时序**：每发前增加约 0.3~1.8 s（最坏 5 s）等待；闸门尾段触发可能因关闸报 `GateClosed`（安全不误发、可恢复）；`FireBlocker` 不改，绝不在关闸时发射。
5. **BIAO 发射瞬间断流/闪帧**：300 ms 宽限只在“在线但无目标/符号矛盾”时生效；若整个 BIAO 离线（`!online`）立即回退原行为，不等待。实车四发录波需核对 `Action::Aim` 进入瞬间帧是否抖动。
6. **物理零偏/装填偏右不在本任务范围**：5o 只解决自动发间视觉 yaw 对中；`orientation_yaw`（当前 -0.037125 rad）与第二发放置偏右（`kLoadAngle=+2.2°`）另行标定/调整。
7. **实车验证安全**：自动发射会真实发射，验收前须清空落区、专人看场、先空发/假视觉。

## 七、下一步

按 SOUL 流程派 **worker**（带本定稿路径、边界与验收标准）实现并自测，再交 **reviewer** 独立审查；审查通过后由用户烧录并按阶段 D 验收。

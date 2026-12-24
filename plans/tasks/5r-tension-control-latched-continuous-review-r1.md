# 任务 5r 审查报告（轮次 1）

VERDICT: APPROVED（无 P0/P1；P2 观察项见后）

审查人：主对话（原派 reviewer bot 因上游 `upstream_error` 未启动，按 5q 先例由主对话独立复核实现 diff 并独立复跑测试/构建核对）
审查时间：2026-12-24
审查对象：定稿 `plans/tasks/5r-tension-control-latched-continuous-final.md` 对应实现
- 模块仓库：`dart-fw/Modules/local/DartLauncher`，提交 `f6bbb35`（full `f6bbb35075ce10abe9850d1555163807ed472ac1`，父 `13dbd82`，分支 `snapshot/local-working-copy`），工作区干净
- 改动文件 13 个（+1039/−444）：`README.md`、`src/dart_params.hpp`、`src/motor_axis.{hpp,cpp}`、`src/tunable_params.{hpp,cpp}`、`src/tension_aim.{hpp,cpp}`、`src/hw/host_port.{hpp,cpp}`、`src/hw/launcher_hw.{hpp,cpp}`、`test/host_test.cpp`
- DartStudio：`tools/dart_studio/web/index.html`（本机源相对 feibiao main `08c5170` 仅 12+/6−，`style.css` 未改）；未改动后端/协议文件
- 禁止文件核对：`git diff --name-only 13dbd82 f6bbb35` 未出现 `safety.*/launch_sequence.*/match_flow.*/mode_logic.*/host_protocol.*/vision_aim.*/tension_port.*/server.py/protocol.py/transport.py/scope.js/twin.py`；遥测帧布局未改

## 一、独立复跑结果

| 项目 | 结果 |
|---|---|
| 主机回归（全新编译 `build-host/review-5r/host_test.exe`，`g++ -std=c++17 -Wall -Wextra -Werror -O1`） | 编译 exit 0；`PASS: 1535229 checks`（较 5q 基线 1535123 增 106，含 `TestFiveR`） |
| HX711 端口测试（全新编译） | `PASS: 2193 HX711 checks` |
| 纯逻辑依赖检查 `Select-String src\*.hpp,src\*.cpp -Pattern '#include\s*[<"](libxr\|stm32\|cmsis\|FreeRTOS\|main\.h)\|#define'` | 零输出 |
| 固件 debug 构建日志 `build/5r-tension-build.log` | 32/32 目标全量重编，`warning:|error:` 匹配 0 条；RAM `35752 B` / FLASH `266068 B` |
| 对象重编核对 | `app_main.cpp.obj` 21:15:15、`launcher_hw.cpp.obj` 21:14:45、`tunable_params.cpp.obj` 21:15:09、`host_port.cpp.obj` 21:14:38、`tension_aim.cpp.obj` 21:15:08、`motor_axis.cpp.obj` 21:15:05，均晚于源码修改且在各文件编译日志中 |
| 固件产物 | `DevC.elf` 9,947,776 B SHA-256 `6ed7ea2a5b4e7aa62a8e716fa2849ceab7e1fcdf71bda9ad297452293ac23644`；`DevC.bin` 266,068 B SHA-256 `6bcf30de229cba53b77f475b7d0d7e461b1a6fa99917c90a756170efe52a1885`（与 worker 汇报一致） |
| DartStudio | `python -m unittest test_protocol test_sessions` 13 tests OK；内联脚本 `new Function` 语法校验通过（1 段脚本） |

## 二、实现核对（对照定稿）

1. **门控与测力口径**：`TensionGateOk` 与 `LauncherHardware::UpdateTensionAim` 门控一致，锁止条件改为 `LatchState::Latched`（Released/Unknown 不动），并保留手动 Aim 组 / `pitch_rate==0` / 流程空闲 / `!SliderMustHold` / 无故障·无急停·非比赛占用 / 遥控在线 / 已回零 / target>0·gain>0。与定稿 3.5 一致。
2. **48..50 写参白名单**：`SetParam` 对 48/49/50 走 `CanWriteTensionParam`（`BaseWriteAllowed` + 非零 48 必须 `Manual+Aim+Latched`；`48=0` 停止与 49/50 只需基础门控）；普通参数仍走 `CanWriteParams`（`Latched` 仍拒）；`ResetAll` 仍按 `CanWriteParams`；`CommitSwap` 以 `pending_tension_only_` 区分，写 48 递增 `staging_tension_seq_`，提交成功 `active_tension_seq_=staging_tension_seq_`。逻辑自洽，无绕过其它参数的路径。
3. **单次武装防切组自启动**：`HostPort::CommitParams` 透出 `tension_seq`；`LauncherHardware::Tick` 在序号变化时 `tension_aim_.Reset()` + `TensionArmOnSeqChange`（`armed = target>0`）；`TensionArmAllow` 在 `gate_ok` 不满足时立即清武装；`UpdateTensionAim` 在门控下降沿 `HoldPosition()`（仅 `pitch_rate==0` 时）并 `Reset()`。门控失效后切回 Aim 组不会自启动，必须重新写 48。
4. **连续平滑调节**：`MotorAxis::TrackRamp` 仅在 `active_ && !jogging_ && rate_>0` 时更新 `end_/rate_`、不重置 `target_`，否则退回 `RampTo`，未改 `RampTo`/`Manual()/Jog(0)` 语义；`TensionAim` 实现 `Disabled→Track→Confirm→Hold`，Track 使用 EMA(α=0.5)+误差比例调速（0.00125 (m/s)/N，下限 1.5 mm/s，上限 10 mm/s）+ 超前限幅 25 mm，近目标减速；Confirm 停稳 100 ms + 延时 200 ms + 3 帧新双站样本均值，不过则最多 2 次补调；软限位方向判断（需增力且 pitch 在下限、需减力且 pitch 在上限）、单站无效/样本过期 500 ms/无新双站样本 1200 ms `SensorStale`、总超时 25 s、Confirm 未停稳 4 s 均实现；Hold 不再输出运动、不追蠕变。
5. **DartStudio 门控**：`computeTensionGate` 8 项与固件 1:1（`mode===1`、`rc_switches` 高 2 位 `===2` 判 Aim 组、`|rc_right_y|<=0.05`、`latch_state===1`、`homed_mask&4`、`fault===0 && (safety_flags&6)===0`、`(safety_flags&32)===0` 流程空闲、`(safety_flags&1)===0` 滑块未托持）；`applyTensionTarget()` 入口复查 gate；停止按钮始终可点；提示与状态徽章文案已按连续调节更新。位定义已对照 `host_protocol.hpp:123/150` 与 `launcher_hw.cpp:727-737` 核实。
6. **日志**：拉力 4 条边沿日志为固定短格式，均 ≤64 B。

## 三、P2 观察项（不阻塞通过）

1. **武装与提交的 10 ms 窗口**：`CommitSwap` 对 `tension_only` 仅查 `BaseWriteAllowed`，`TensionArmOnSeqChange` 只看 `target_n>0`，而 `Tick` 中 `UpdateTensionAim()` 在 `CommitParams` 之前执行。若写 48 后、提交前瞬间切到非 Aim 组，提交仍会成功且在下一拍门控检查时才清武装（正常人类拨杆操作不可能在 10 ms 内切走再切回）。实际不自启；后续可考虑在武装时也要求 `gate_ok` 或提交时校验 Aim+Latched，使语义更闭环。
2. **UI 摇杆门控比固件死区更严**：固件 `kStickDeadband=0.10` 时 `pitch_rate` 已为 0，UI 用 `<=0.05` 会保守地灰置/提示摇杆未回中；方向安全，非缺陷，台架知悉即可。
3. **闭环超调/滞后**：RS485 150~300 ms 滞后下 EMA+比例减速+Confirm 补调属工程折中，台架若见过冲可在线调小 `ParamId 50`（如 0.0025→0.0018）；上膛带载动 pitch 仍需按定稿先 ±5~6 N 小幅验证电流/声音/温度。
4. **上位机状态徽章**为不改遥测协议下的推断（`连续调节中/终点确认中` 由 `pitch_pos/target/vel` 推断），50 Hz 遥测下有轻微跳变；不影响固件闭环。
5. **推送与同步待做**：本机 `tools/dart_studio/web/index.html` 的 5r 改动尚未进入 `li718peizhe/feibiao` main，小电脑与 `handoff.md` 仍为 5q 状态，由阶段 5 worker 完成。

## 四、结论

实现与定稿一致，未越界改禁止文件，独立复跑主机测试、HX711 测试、依赖检查、固件构建产物与 DartStudio 测试均通过；无 P0/P1。**APPROVED**，可进入阶段 5（推 `feibiao` main、同步小电脑、更新 `handoff.md`）；烧录与台架验收按定稿 6.3 由用户执行（烧录前退膛、不带镖、手离开机构、前方无人）。

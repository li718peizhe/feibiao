# 任务 5q 审查报告（轮次 1）

- **日期**：2026-12-24
- **审查对象**：模块提交 `13dbd82`（`Add tension aim closed loop and tension control page`，父 `731573c`，10 files `+767/-6`，分支 `snapshot/local-working-copy`，工作区干净）；DartStudio `tools/dart_studio/web/index.html`、`web/style.css`。
- **定稿**：`plans/tasks/5q-tension-aim-closed-loop-final.md`
- **审查方式**：独立复跑主机测试、纯逻辑依赖检查、固件构建与哈希核对、前端脚本语法检查，并逐项读 diff 对照定稿。（opencode reviewer 与前两次 worker reviewer 均因模型/供应商错误未完成，本轮由主对话代行独立复核，命令与结果如下。）

## 1. 独立复跑结果（原始）

| 项目 | 命令/对象 | 结果 |
|---|---|---|
| 主机测试 | 模块目录 mingw g++ `-std=c++17 -Wall -Wextra -Werror -O1 -Isrc test\host_test.cpp src\*.cpp` | `PASS: 1535123 checks`（5o 基线 1535058，+65；含 `TestFiveQ`） |
| HX711 测试 | `build-host\hx711_port_test.exe` | `PASS: 2193 HX711 checks` |
| 纯逻辑依赖 | `Select-String src\*.hpp,src\*.cpp -Pattern '#include (libxr|stm32|cmsis|FreeRTOS|main\.h)|#define'` | 零输出 |
| 固件构建 | `cmake --build --preset debug -j 1` | exit 0；`[0/2]..[1/2]` 无重编（worker 19:17 构建后源码未再变），零错误、零模块 warning |
| ELF | `build/debug/DevC.elf` | 9,938,360 B，SHA-256 `298eb564b2a548a6f7715b83a0c9f514cacb9cca8365112d3c76bcaed9d765ce`（与报告一致） |
| BIN | `build/debug/DevC.bin` | 264,716 B，SHA-256 `c1cdd0de4be76ad1dc5fda3fcaec47cb37beb86b1cb08da28a0b2aa4717fd850`（一致） |
| obj 重编 | 五个目标 obj 时间戳 | `app_main/launcher_hw/tunable_params/host_port/tension_aim` 均 2026-12-24 19:16–19:17，已随本次改动重编 |
| 前端脚本 | 抽取 `index.html` 内联 `<script>` 后 `node --check` | exit 0 |

尺寸：RAM 35,720 B / FLASH 264,716 B（5o 基线 35,576 / 259,396；+144 / +5,320，与新增模块/参数/UI 说明量级相符）。

## 2. 逐项对照定稿

1. **参数**（`src/tunable_params.hpp:53-58`、`.cpp:59-62,175-181,227-233`）：`48 kTensionTargetN 0..230 默认0`、`49 kTensionAimToleranceN 0.5..10 默认1.5`、`50 kTensionPitchGain 0..0.010 默认0.0025`，均 `clamp_on_oob=true`；`47` 不存在（`TestFiveQ` 断言 `FindDesc(47)==nullptr`）；`37..44` 未动。`host_port.cpp:130` 缓冲 48→64（现 41 项）。
2. **纯逻辑**（`src/tension_aim.{hpp,cpp}`）：`Disabled/WaitSettle/WaitDelay/Collect/Hold`；停稳连续 100 ms、延时 300 ms、双站 `valid && samples>0 && age<=500 ms` 且双 `samples` 均更新后取 4 帧平均；`F_obs=0.5*(F_L+F_R)`；`err=target-F_obs`；`delta=Clamp(-gain*err, ±15 mm)`、`desired=Clamp(target+delta, min, max)`；`|err|<=tol`→`Reached`；夹死→`LimitHit`；14 步/25 s/4 s 未停稳→`Stopped`；任一失效或采集 1200 ms 超时→`SensorStale`；Hold 后不发新目标。方向、限位、容差与定稿一致。
3. **适配层**（`src/hw/launcher_hw.cpp:856-918`）：`UpdateTensionAim()` 在 `UpdateVisionAim()` 之后、`sequence_.Tick()` 之前；门控 9 条与定稿一致（`kPitchInstalled`、pitch 已回零非回零中、`Mode::Manual`、`group==Aim && pitch_rate==0`、`latch==Released`、`!sequence_.Busy() && !SliderMustHold`、`fault==None && !estop && !match_override && !leave_manual`、`remote_online`、目标/增益 > 0）；`RampTo(target, 0.010 m/s)`；下降沿在 pitch 已回零非回零中时 `HoldPosition()` 并 `Reset()`；参数版本变化 `vision_aim_.Reset()` + `tension_aim_.Reset()`。`PublishHostSnapshot` 仅把力换算改为引用 `kTensionLeftZeroRaw/kTensionRightZeroRaw/kTensionNPerRaw`，帧布局未动。
4. **安全红线**：`safety.*`、`launch_sequence.*`、`match_flow.*`、`mode_logic.*`、`motor_axis.*`、`host_protocol.*`、`vision_*`、`tension_*` 驱动均未改；闭环不产生 `SafetyFault`、不写 `state_.aimed`、不进发射/开锁判据；上膛态由于 `latch==Released` 硬门控无法移动 pitch。
5. **日志**：仅 `Reached/LimitHit/SensorStale/Stopped` 四个边沿；实测格式串按中文 3 B/字估算最长 `~42 B`，均 ≤64 B。
6. **DartStudio**：仅 `web/index.html`、`web/style.css` 变更（server/protocol/transport/scope/twin 未动）；`param_set 48` 直接走 `send()` 绕开 50% 确认弹窗，拖动不发包；「停止」写 `48=0`；映射表可编辑/增删/重置并 `localStorage`；占位 3 点与外推提示、`est_pitch>95` 橙色告警、`classifyParamGroup` 归组、CSV 采数行均存在。字段名与后端广播一致（`rs485_l_force_n/pitch_pos/pitch_target/pitch_vel/latch_state/homed_mask/safety_flags`）；用户输入经 `Number()` 归一，`note` 用 `escapeHtmlAttr` 转义，无明显注入路径。
7. **规范**：只改定稿允许文件；无新增宏/异常/RTTI/`std::function`；`src/` 无 LibXR 依赖；测试为行为断言（参数门控、方向、100/300 ms 时序、4 帧、Reached、LimitHit、SensorStale、Disabled、14 步/25 s/4 s）非空壳；既有断言仅把 5m 参数表 38 项/48 槽更新为 41/64，未删减。

## 3. 结论

**VERDICT: APPROVED**（无 P0/P1）。

### P2 观察（不阻塞烧录/台架）
1. 遥测不含 `group/摇杆`：UI「应用」只按近似门控亮起，若不在手动 Aim 组或摇杆未回中，参数会写入但闭环不动。操作时须先在手动 Aim 组、右摇杆回中再点应用。
2. UI「遥控在线」用 `fault!==1` 推断，与其他故障并存时可能显示 ✓；整体仍被「无故障」chip 拦下，仅显示层面。
3. `SensorStale/Stopped/LimitHit` 后进入 Hold，测力恢复不会自动续调，需重新点「应用目标」（定稿「不追蠕变」的预期行为）。
4. 「停止」不检查 `PARAM_ACK` 结果；上膛/自动态写入会被固件拒绝，日志仍写「已发送」。
5. 15 m 预计 `est_pitch>95 mm`，UI 会提示；台架需确认停在 +95 mm 时只报「拉力触限」、无故障。

### 烧录/台架注意
- 板上仍是 5o 镜像；5q BIN 264,716 B（哈希见上），用 1000 kHz `reset halt` + BIN 序列烧录，烧录前退膛、不带镖、手离开机构、前方无人。
- 台架首项先验方向：设「当前均值 +4 N」应使 pitch 向下、设定值 -4 N 向上；中途推右摇杆/切组/点停止必须立即停。

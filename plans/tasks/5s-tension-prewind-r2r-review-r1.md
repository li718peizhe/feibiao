# 任务 5s 审查报告（轮次 1）

VERDICT: APPROVED（无 P0/P1；P2 观察项见后）

审查人：主对话独立复核（沿用 5q/5r 先例，避免 reviewer bot 上游错误阻塞；独立读 diff、独立重编译/复跑测试与核对产物）
审查时间：2026-12-24
对象：定稿 `plans/tasks/5s-tension-prewind-r2r-final.md` 对应实现
- 模块仓库：`dart-fw/Modules/local/DartLauncher`，提交 `d4eaada`（full `d4eaadae201918db0f13d095dc85742457b980d8`，父 `f6bbb35`，分支 `snapshot/local-working-copy`），工作区干净
- 改动 8 文件（+501/−1024）：`README.md`、`src/dart_params.hpp`、`src/tunable_params.{hpp,cpp}`、`src/tension_aim.{hpp,cpp}`、`src/hw/launcher_hw.cpp`、`test/host_test.cpp`；禁止文件与遥测布局未改（`git diff --name-only f6bbb35 d4eaada` 核对）
- DartStudio：`tools/dart_studio/web/index.html`（相对 feibiao main `b391830` 仅 432+/67−）与 `web/style.css`（+40）；后端/协议/vision.js 未改

## 一、独立复跑结果

| 项目 | 结果 |
|---|---|
| 主机回归（全新编译 `build-host/review-5s/host_test.exe`，`g++ -std=c++17 -Wall -Wextra -Werror -O1`） | 编译 exit 0；`PASS: 1535166 checks`（含更新后的 `TestFiveQ/TestFiveR` 与新增 `TestFiveS`） |
| HX711 端口测试（全新编译） | `PASS: 2193 HX711 checks` |
| 纯逻辑依赖检查 | 零输出；改动 src 无新增 `vector/function/try/throw/dynamic_cast/typeid/#define` |
| 固件 debug 构建日志 `build/5s-tension-build.log` | `warning:|error:` 0 条；RAM `35640 B` / FLASH `263924 B` |
| 对象重编 | `app_main.cpp.obj` 21:59:36、`tunable_params` 21:59:30、`tension_aim` 21:59:29、`launcher_hw` 21:59:06（均晚于改动/头文件） |
| 固件产物 | `DevC.elf` 9,894,072 B SHA-256 `3913f61e8d96d2f9fb14ce05c4fe2ce223392bc30b12481c53b2bd818a5840a0`；`DevC.bin` 263,924 B SHA-256 `74873b319d7d71edd278ecccc23d0cc0233cac9434dae28ea0c803405891b5b1`（与 worker 汇报一致） |
| DartStudio | `python -m unittest test_protocol test_sessions` → 13 tests OK；内联脚本 `new Function` 语法校验通过；本机 index.html SHA-256 `1c1671dc…a2ad6`、style.css `f961c739…ed72` |

## 二、实现核对（对照定稿）

1. **参数与停止语义**：`ParamId 48` 改为 `TensionPitchTargetMm`（`kParamTable` 范围 `-100..120`、默认 `-100`、clamp）；`49/50` 已从枚举/参数表/RuntimeParams/Read/Write 移除，参数表 39 项（`TestFiveQ/TestFiveS` 断言 Count==39、49/50/51 为 `UnknownParam`、SchemaHash 变化）；`dart_params.hpp` 清理 5r 常量、保留定位/力换算常量并新增 `-100/-99` 哨兵。
2. **写参白名单**：`IsTensionParam` 仅 48；`CanWriteTensionParam(gate,value)` = `BaseWriteAllowed` +（`value > -99` 时要求 `Manual+Aim+Released`）；`value <= -99` 停止只需基础门控（`Latched/Slider/Powerless` 放行）；写 48 均递增 `staging_tension_seq_`，`pending_tension_only_`/`CommitSwap`/`ResetAll` 沿用 5r；普通参数在 `Latched` 仍拒。
3. **纯逻辑状态机**：`Disabled/Moving/Hold` + `Reached/LimitHit/Stopped`；`!allow || target_mm <= -99` Reset；`Disabled→Moving` 只输出一次 `start_ramp` 与 `Clamp(raw_m, pitch_min, pitch_max)`，记录 `limit_clamped_`（±1e-6 边界）；`pitch_settled` 连续 100 ms → `Reached`（未夹紧）或 `LimitHit`（请求超软限位）；25 s 总超时 → `stop_hold=true + Stopped`；`Hold` 不再输出。`TensionGateOk` 锁止条件为 `Released` 且 `target_mm > -99`；单次武装 `TensionArmOnSeqChange` 按 `target_mm > -99` 武装、门控不满足清武装。
4. **适配层**：`launcher_hw` 门控填 `Released/target_mm`，`start_ramp → RampTo(target_m, 10 mm/s)`；`(stop_hold||falling) && pitch_rate==0 && Homed && !Homing → HoldPosition()`；`falling → Reset()`；不再在闭环内读测力；三条日志格式 ≤64 B。上膛/切组/推摇杆/写停止/故障均刹停且切回不自启。
5. **DartStudio**：映射拆为 `tensionForceForDistance` + `tensionPitchForForce`（force 分段线性/`-3.0 mm/N` 外推/默认公式），预览拆解「基础 + R2R 偏置 = 下发 48=mm」并提示软限位；`clampTensionPitchCmd` 限制 `[-98,120]` 避开停止哨兵；`applyTensionTarget` 入口复查 8 项门控并写 `48=mm`；停止写 `48=-100` 始终可点；8 项门控第 4 项为 `latch_state===2`；R2R 抓拍（`latch=1`、`busy=0`、`slider_must_hold=0`、`fault=0`、稳态 500 ms、10 帧、`F_L/F_R>80 N`、每上膛周期一次、`latch=2` 复位）、匹配条件（`lastAppliedTargetN>0` 且 `|pitch-lastApplied|<=2 mm`）、死区 1.5 N、`delta=-0.7*err*compliance`、单步 ±15 mm、总 ±40 mm、localStorage `dartstudio.tensionR2r.v1`、自动更新开关/采纳/清零齐全，且不向机构发任何自动命令；状态徽章与提示已更新；BIAO 面板/`vision.js` 引用保留。
6. **无协议/后端改动**：`server.py/protocol.py/transport.py/twin.py` 无 48 或参数数硬编码，无需改动；DartStudio 测试 13 OK。

## 三、P2 观察项（不阻塞通过）

1. **软限位目标的 R2R 匹配**：`lastAppliedPitchMm` 记录的是下发值而非固件夹紧后的实际目标；如 15.0 m（≈99.8 mm→固件 95 mm）上膛后 `|pitch-下发|≈4.8>2 mm`，会显示「未更新 R2R 偏置」而不校验。15 m 属不可达预期触限，不阻塞；后续可把比较基准夹到 `[-75,95]`。
2. **页面刷新后上膛期误显**：若刷新页面时 48 仍为有效位置、上膛中且 `lastAppliedTargetN=0`，抓拍会提示「上次应用目标缺失，未更新」并把徽章置为「已上膛·建议复调」；仅显示层误导，不影响机构，后续可只在有有效目标上下文时抓拍。
3. **10 ms 武装/提交窗口**：与 5r 相同（`UpdateTensionAim` 早于本拍 `CommitParams`，写 48 后 10 ms 内切组会被下一拍门控清武装），实际不会自启。
4. **上膛后不自动重调**：R2R 只在「退膛→应用→上膛」跨周期生效；四发连发内 pitch 固定；需要复调时人工退膛再应用（用户确认不自动动上膛/退膛）。
5. **48 语义/参数表变化**：旧 5q/5r 页面或脚本按 48=N、49/50 解读会不对；必须同步部署新 DartStudio 并 F5，历史记录注明 5q/5r 的 48=N 与 5s 的 48=mm 区别。
6. **UI 摇杆门控 0.05 比固件死区 0.10 更严**（保守，沿用 5r）；R2R 柔度/阻尼/限幅为初值，面板可调、换筋清偏置。

## 四、结论

实现与定稿一致，未触碰禁止文件/遥测布局；独立复跑主机测试、HX711、依赖检查、构建产物与 DartStudio 测试均通过；无 P0/P1。**APPROVED**，可进入阶段 5：推 `li718peizhe/feibiao` main、同步小电脑（保留本地 6 个修改文件与 telemetry/records、Chrome F5）、更新 `handoff.md`；烧录与台架验收按定稿 5.3 由用户执行（退膛、无镖、解除储能、手离机构、前方无人；1000 kHz `reset halt` 序列）。

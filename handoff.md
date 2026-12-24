# 飞镖发射架项目交接（2026-12-23 更新；Orca 主对话编排 / worker 执行 / reviewer 审查）

写给接手这个项目的 AI 与队友。先读“当前状态”“下一步”“工作方式”“代码规范”“关键安全规则”，其余按任务查。

2026-11-13 以前的完整记录（逐轮调试经过、旧日志分析、10 月历史、完整提交表）在 [.backup/handoff.md.20261113.bak](.backup/handoff.md.20261113.bak)。要查某件事的来历时按关键词搜索，不整份读。

文档入口：
- [plans/rules-2027-dart.md](plans/rules-2027-dart.md)：规则条款（带原文行号）、长期计划（第五节）、完整形态考核（第七节）、2027 通信协议核对（第八节）。查规则先看这份。
- [DartLauncher README](dart-fw/Modules/local/DartLauncher/README.md)：功能、遥控、各流程、比赛流程、状态打印的完整说明。
- [plans/tasks/](plans/tasks/)：已实施的最新为 [任务 5o 自动模式发射前视觉 yaw 对中](plans/tasks/5o-auto-salvo-vision-aim-final.md)（2026-12-23 实施、审查 `APPROVED`、烧录并实打验收通过，见下文）；前序 [5m 视觉 yaw 增量闭环瞄准接入](plans/tasks/5m-vision-yaw-aim-final.md)（2026-12-20 A/B 合稿，已实施、台架标定与收敛/安全验证通过、阶段 5 默认值固化 945 并过审；审查报告 `5m-vision-yaw-aim-review-r1.md`、`5m-vision-yaw-aim-review-r2.md`；最终镜像待烧录、未实车）；[5l 皮筋衰减监测与科研数据档案](plans/tasks/5l-rubber-decay-monitoring-final.md)（2026-12-15 21:09 定稿，状态已规划，按用户指示只交定稿、未派 worker；其实施时取代 5e 未实施部分）；[5k 视觉协议 v1.1 修订与电控视觉帧接入](plans/tasks/5k-vision-protocol-integration-final.md)（A/B 合稿，已实施、自测、固件构建并过审，待台架/实车验收）；[5j 四发半自动/连发换弹闭环 + 故障/超时蜂鸣器报警](plans/tasks/5j-four-dart-reload-closure-final.md)（A/B 合稿，已实施、自测、固件构建并过审，用户 2026-12-19 确认已烧录，待实车验收）；[5i 推杆 PWM 换口至 C1](plans/tasks/5i-crank-pwm-tim1-ch1-final.md)（已过审，待实车确认接线无抽搐）；[5g 半自动全流程](plans/tasks/5g-semi-auto-full-flow-final.md)；[5f 舵机防抽搐](plans/tasks/5f-reload-servo-stall-fix-final.md) 仅舵机部分通过审查，堵转放宽已撤回；[5e 皮筋稳定性监测](plans/tasks/5e-rubber-stability-monitoring-final.md) 已被 5l 取代，不再单独实施。
- [plans/dart-fw-libxr.md](plans/dart-fw-libxr.md)：早期固件总计划，只按需查段落，不给 Codex 读。

## 当前状态（2026-12-24 深夜核对：任务 5r 拉力闭环修复已完成审查 `APPROVED` 并推 `li718peizhe/feibiao` main `b391830`，小电脑 `~/feibiao` 已同步至 `b391830`，本机/小电脑 DartStudio 已更新 5r 8 项门控与连续调节提示，Chrome 已刷新；**5r BIN 待烧录与台架验收**；此前板上遥测出现 41 项参数且含 `48/49/50`，推测已烧 5q 或等效镜像，待烧 5r 确认；此前烧录的 **5o 镜像**为提交 `731573c`，ELF SHA-256 `2242eb49…c8331e`，`DevC.bin` 259,396 B；自动模式发射前 5o 视觉 yaw 对中已实打验收（两轮第 3/4 发正中靶心：靶实际水平≈16.2 m、靶心离地≈1.4 m、出镖仰角37°；回退 gain=0/无目标通过、小位移再捕获通过，item 36 已关闭）；真实 BIAO 链路已通，`orientation_yaw=-0.030875 rad(-1.769°)`（小电脑 BIAO 配置，已实打验证），在线 `ParamId 46 VisionAimTolerance=0.05°`（RAM，板复位回 0.15°）；皮筋拉力—落点距离第一轮 12 发 + 16.2 m/1.4 m 靶心数据已记录（item 35 已关闭；线性外推的 19.4 m 作废）；5m/5n/5o 源码与文档已推 `li718peizhe/feibiao` main；5l 皮筋衰减监测已定稿待实施；5q 已推 `0930962` + `75baa9f`（恢复 BIAO 面板/遥测卡/`vision.js` 引用并与 5q 拉力页三方合并，`vision.js` 未改）+ `08c5170`（修复拉力页卡片裁切与右栏 tab 溢出）；小电脑 `~/feibiao` 已到 `b391830`，保留本地 6 个修改文件（HANDOFF.md、bridge_agent.py、server.py、transport.py、web/index.html 12 行、web/vision.js）与未跟踪 telemetry/records；BIAO/bridge/studio 服务运行（8760/8761/8766），`/api/vision/status` 正常、`detected=false`（画面无目标/靶灯），页面同时含 BIAO 面板与「拉力」页；今晚采数记录器输出在 `records/20261224_5q_tension/telemetry.jsonl`；5q/5r 仍待台架/实车验收（上膛带载动 pitch 先 ±5~6 N 小幅验证，5r 须重烧）；剩余：±280mm 双向再捕获（受软限位限制左向）、25m 验收、5p 固化 0.05°/再捕获 0.10°、第二发放置偏右观察）

2026-12-23 **任务 5o（自动模式发射前接入视觉 yaw 对中）实施完成、已烧录并实打验收通过**：
- 定稿 `plans/tasks/5o-auto-salvo-vision-aim-final.md`（A/B 合稿；采纳 B 版：`Action::Aim` 步自动视觉窗口 5 s、无目标/符号矛盾 300 ms 宽限、进 `Hold` 即结束不额外等 BIAO `direction=0`、超时停止新 `RampTo` 并等电机停稳放行、39 B 超时日志；经 `Action::Aim` 统一覆盖四发连射/半自动单发/无换弹单发/比赛自动发射；不改 `Safety`/`FireBlocker`/`Aimed()`/`MatchFlow`/`ModeLogic`/参数表/遥测布局/88 步步骤名/YAML）。
- 模块本地提交 `731573c213efd8f7078dc3c7b5aa05e2bff0553d`（`Enable vision yaw aim before automatic shots`，父 `c9d8eb7`，10 文件 `+714/−9`，工作区干净；未 push origin、未同步 `xrobot-local`、未跑 `xrobot setup/gen`）。
- 验证：`host_test.exe` PASS `1535058 checks`（较 `c9d8eb7` 基线 1534997 净增 61，含新增 `TestFiveO()`；任务记录早先 1535009 为旧口径）、`hx711_port_test.exe` PASS `2193`、纯逻辑依赖检查零输出；`cmake --build --preset debug -j 1` 零错、模块零新警告，`app_main/launcher_hw/launch_sequence/vision_aim` 等 obj 重编，RAM `35576 B`（+8）/ FLASH `259396 B`（+1112）；`build/debug/DevC.elf` SHA-256 `2242eb49d8d1b16038dfbdde79599c560a05e1e73083672cf84f77dfa5c8331e`（9,726,920 B），`DevC.bin` 259,396 B（SHA-256 `0d9a517350c6c7ce834684f92ae26e3741d69bbf9c7c8066c1a44898bc26deab`）。
- reviewer 第 1 轮独立审查 `APPROVED`（`plans/tasks/5o-auto-salvo-vision-aim-review-r1.md`，无 P0/P1；P2 观察项：检查数口径、`!allow` 就绪回退细节、超时日志边沿延迟、固件仓根目录 5o 前遗留脏文件；首个 reviewer 因 opencode 默认模型不支持失败，改用 opencode/deepseek-v4.1-flash-free 重试通过）。
- 状态：代码/测试/构建/审查完成；**待用户烧录 5o 镜像**（`build/debug/DevC.bin` 259,396 B，按既有 100 kHz `reset halt` 序列；烧录前退膛、不带镖、解除储能、手离机构、前方无人）并做台架/实车验收：每发 `Aim` 步视觉拉回、离线/无目标/gain=0/软限位/5 s 超时回退、比赛闸门关闭拦截、手动 Aim 回归、真实 BIAO 四发连射横向散布。
- 另：BIAO `orientation_yaw` 现为 `-0.037125 rad(-2.127°)`（针对整体右偏 10 cm 的修正），尚未实打验证；当时 yaw≈126.7 rad 接近正软限位且画面无靶；烧录后需重新回零并把靶放回画面再验证落点。
- 2026-12-23 晚 5o 上板测试（小电脑 `records/20261223_5o_test/telemetry.jsonl`）：两轮各 4 发。第 1 轮（shots 1~4，yaw≈128.17 rad）第 3/4 发视觉丢靶（`flags=3`、`has_target=false`）、第 2 发 `yaw=-0.30° dir=2`，且 `yaw_target` 6 s 内未更新（基本未对中）；第 2 轮（shots 5~8）5o 生效：`yaw_target` 随 Aim 步 `116.40→113.25→114.84 rad` 调整，发射瞬间视觉 `yaw≈-0.02/+0.09/+0.04/-0.15°`、`dir=0/0/0/2`、`fault=0`。用户确认右偏 10 cm 来自第 2 轮（视觉已对中）数据；已再次把 `orientation_yaw` 由 `-0.037125` 改为 **`-0.030875 rad(-1.769°)`**（+0.00625 rad；备份 `/tmp/camera_calibration.yaml.bak_*`）并重启 BIAO；重启后 BIAO `detected=true`、`yaw=+0.249°`、`direction=1(左)`、`flags=7`；当时板 `mode=0`、`yaw_target=yaw_pos=111.15 rad`，切到手动 Aim/自动档后闭环预计步进约 +4.1 rad（到约 115.26 rad）重新对中；待再打一轮验证落点。已通过 DartStudio 在线把 `ParamId 46 VisionAimTolerance` 由 `0.15°` 改为 **`0.05°`**（0.0008727 rad；RAM，板复位回 0.15°）；`kVisionAimReacquireRad=0.30°`（Hold 再捕获阈值）仍为编译常量，手动/空闲 Hold 下小偏差不动；5o 每发 `Aim` 前 Reset，按 tolerance 0.05° 重新调。若要持久默认 0.05° 并把再捕获阈值降到 0.10° 左右，需改固件 + 重新烧录。
- 2026-12-23 20:04 二次重标 `orientation_yaw=-0.030875 rad(-1.769°)` + 在线 `ParamId 46=0.05°` 后测试：20:08~20:09 四发（shot 13~16）`fault=0`、`homed=31`；每发前视觉 `flags=7`、`has_target=true`、`yaw≈-0.058°~+0.01°`、`dir=0`。**5o 生效证据**：第 3 发（shot 15）发射前约 0.89 s 在 `Action::Aim` 步（`mode=2`、`latch=1`）`yaw_target` 由 116.23 步进到 115.30 rad（Δ≈-0.93 rad≈0.056°），发射瞬间 `yaw_target=yaw_pos=115.31`、视觉 `yaw=-0.056°`、`dir=0`。用户确认第 3 发（shot 15）与第 4 发（shot 16）**均正中靶心**。两发拉力：`pitch=89.60 mm`；shot 15 左端观测力 **166.9 N**（raw 76）、右端 **162.7 N**（raw 75）；shot 16 左端 **168.9 N**（raw 77）、右端 **162.7 N**（raw 75）；已追加到 `measurements.csv`（round 4，shot 15/16，距离按 16 m 靶心记 16.0 m）与 `records/20261223_5o_test/notes.md`。
- 2026-12-23 20:11~20:12 又一四发（shot 17~20，同 pitch=89.60 mm）：第 3 发（shot 19）与第 4 发（shot 20）**也正中靶心**（用户确认）；shot 19 左端观测力 166.9 N / 右端 162.7 N，shot 20 左端 166.9 N / 右端 162.7 N；全程 `fault=0`、`homed=31`、每发前视觉 `flags=7`、`dir=0`、`yaw≈0.00~+0.01°`（shot 19）、`-0.05°`（shot 20）。shot 20 前 5o 在 `Action::Aim` 步把 `yaw_target` 由 112.21 步进到 111.34 rad（Δ≈-0.87 rad≈0.053°），再次验证自动发前视觉对中。已追加 `measurements.csv`（round 5，shot 19/20）与 `5o_test/notes.md`。
- 2026-12-23 20:25~20:30 **5o 回退项实打验证通过**：A) `ParamId 45 VisionYawGain=0` 冻结视觉后自动连发 shots 25~28（20:25:26~20:26:34）：`yaw_target/yaw_pos=109.80 rad` 全程不动、`fault=0`、`darts 4→0`、四发正常完成不卡 Aim；随后写回 45=945。B) 靶灯关闭（BIAO `detected=false`、`tx_state=0`；板 `flags=3`、`has_target=false`、`online=true`、`ParamId 45=945/46=0.05°`）自动连发 shots 29~32（20:29:30~20:30:40）：同样 `yaw_target/yaw_pos=109.80` 不动、`fault=0`、`darts 4→0`、无 5 s 等待；用户笑称“一发没中”，即无视觉参与符合预期。记录见 `records/20261223_5o_test/notes.md`。
- **5o 收尾（2026-12-23，用户确认“小位移再捕获通过 + 回退通过”）**：任务 5o 完成并关闭。小位移再捕获：普通移靶后 shots 33~36 正常，5o 在 shot 35 前将 `yaw_target` 119.79→121.17 rad（Δ≈1.38 rad≈0.084°），每发前 `flags=7/dir=0`、`fault=0`；完整 ±280mm 双向（16 m≈±1°）因当前 yaw 近正软限位（129.97 rad；当时约 121.17，左移余量约 0.53°≈14 cm，右向 28 cm 余量充足）未做，留在后续/25 m 验收。未固化的默认值：`ParamId 46=0.05°` 仅在 RAM，板复位会回 0.15°；`kVisionAimReacquireRad=0.30°` 仍是编译常量；5o 提交 `731573c` 与 `orientation_yaw=-0.030875` 尚未推 feibiao main。

2026-12-24 **任务 5q（拉力瞄准闭环 + DartStudio 拉力控制页）实施完成、审查通过、已推送并同步小电脑，待台架验证与采数**：
- 定稿 `plans/tasks/5q-tension-aim-closed-loop-final.md`（A/B 合稿：采纳 B 版参数号 48/49/50（47 预留 5p）、参数缓冲 64、停稳 100 ms + 延时 300 ms + 4 帧平均、增益 2.5 mm/N、单步 15 mm、14 步/25 s、容差 1.5 N、不追蠕变、下降沿 `HoldPosition`、UI 可编辑映射/直输力/采数行；采纳 A 版仅 `latch=Released` 可动 pitch，更保守）。
- 模块本地提交 `13dbd82`（父 `731573c`，10 文件 `+767/−6`；新增 `src/tension_aim.{hpp,cpp}`，改 `dart_params.hpp`、`tunable_params.*`、`hw/host_port.cpp`、`hw/launcher_hw.*`、`test/host_test.cpp`、`README.md`；DartStudio 只改 `web/index.html`、`web/style.css`，`server.py/protocol.py/transport.py/scope.js/twin.py` 未动）。未 push、未同步 `xrobot-local`、未跑 `xrobot setup/gen`。
- 行为：`ParamId 48 kTensionTargetN`（0 关闭，仅 RAM）、`49 kTensionAimToleranceN`（默认 1.5 N）、`50 kTensionPitchGain`（默认 0.0025 m/N）；手动 Aim 组、未上膛（Released）、流程空闲、遥控在线、无故障时，按双端观测力均值（不称合力）小步调 pitch，到位/触限/测力失效/超步即停；门控下降沿 `HoldPosition` 刹停残余 `RampTo`；不改安全/发射/遥测布局。
- 验证：`host_test.exe` PASS `1535123 checks`（5o 1535058，+65，含 `TestFiveQ`）、`hx711_port_test.exe` PASS `2193`、纯逻辑依赖检查零输出；`cmake --build --preset debug -j 1` 零错零模块警告，`app_main/launcher_hw/tunable_params/host_port/tension_aim` obj 均重编，RAM `35720 B`/FLASH `264716 B`；ELF SHA-256 `298eb564b2a548a6f7715b83a0c9f514cacb9cca8365112d3c76bcaed9d765ce`（9,938,360 B）、`DevC.bin` 264,716 B `c1cdd0de4be76ad1dc5fda3fcaec47cb37beb86b1cb08da28a0b2aa4717fd850`；DartStudio unittest 13 OK、`node --check` 通过。
- 审查：opencode reviewer 两次、worker reviewer（codex/dsh）各一次均因模型/供应商错误未完成，由主对话独立复核 diff 并复跑，`APPROVED`（无 P0/P1；P2：UI 无法判手动组/摇杆、测力恢复需重新「应用」、停止不查 ACK、15 m 预计触限），报告 `plans/tasks/5q-tension-aim-closed-loop-review-r1.md`。
- 推送与小电脑同步（2026-12-24）：5q 已推 `li718peizhe/feibiao` main——`0930962`（`feat(5q): tension aim closed loop and DartStudio tension control page`）+ `75baa9f`（`fix(dart_studio): restore BIAO vision panel merged with 5q tension page`：以 `02e0f68` 为 base 三方合并，恢复 BIAO 相机面板/遥测卡/`vision.js` 引用并保留 5q 拉力页，`vision.js` 未改；修复 `0930962` 整文件覆盖导致 BIAO 面板丢失的回归）。小电脑 `~/feibiao` 已到 `75baa9f`，保留本地 6 个修改文件（HANDOFF.md、bridge_agent.py、server.py、transport.py、web/index.html 12 行、web/vision.js）与 3 个本地 telemetry（`records/20261223_5o_test/telemetry.jsonl`、`records/20261223_tension_range/telemetry.jsonl`、`tension_live.jsonl`），未 commit/push。
- 链路与板上状态：BIAO/bridge/studio 已在 tmux 运行（8760/8761/8766），`/api/vision/status` 正常、`detected=false`（画面无目标/靶灯），页面同时含 BIAO 面板与「拉力」页；板上遥测出现 41 项参数且含 `48/49/50`（默认 0 / 1.5 N / 0.0025 m/N），说明板上已是 5q 或等效镜像，待确认；当前 `fault=1 RemoteOffline`、`homed_mask=0x10` 仅摆臂，待用户开遥控器回零后台架验证。今晚全速记录器已启动（`/home/atspd/logger_5q.py`），落盘 `tools/dart_studio/records/20261224_5q_tension/telemetry.jsonl`；5q 仍待台架/实车验收（方向、切组/停止即停、触限、逐发采数）。
- 待用户：板上已见 48..50（推测已烧 5q，待台架验证与采数）；若需重烧按 1000 kHz `reset halt` 序列（先退膛、不带镖、手离开机构、前方无人），台架先验方向（当前均值 +4 N 应向下、-4 N 向上）与切组/停止即停，再逐发采「拉力—落点」数据；15 m 预计停在 +95 mm 软限位并报 `拉力触限`。

2026-12-24 **任务 5r（修复 5q 拉力闭环：上膛态测力 + 连续平滑调节 + 防切组自启动）实施完成、审查 `APPROVED`、已推 feibiao main 并同步小电脑**：
- 现场根因（5q 小电脑 logger `records/20261224_5q_tension/telemetry.jsonl`）：映射表 164.8/179.5/185.5 N 都是上膛（Latched）发射前预紧力，5q 只允许 `latch==Released`，松弦态物理上只能到 15~35 N，追不到目标一路顶限位；原控制律每步 ≤15 mm 后强制停稳 100 ms+延时 300 ms+4 帧，顿挫；`ParamId 48` 无组别/单次武装，切回 Aim 自动恢复；上膛态写参被 `CanWriteParams()` 全锁。
- 定稿 `plans/tasks/5r-tension-control-latched-continuous-final.md`；实现提交 `f6bbb35`（父 `13dbd82`，13 文件 `+1039/−444`：`README.md`、`src/motor_axis.{hpp,cpp}`（新增 `TrackRamp`：斜坡运行中只更新 `end_/rate_` 不重置 `target_`）、`src/dart_params.hpp`（连续调节常量）、`src/tunable_params.{hpp,cpp}`（48..50 专用白名单 `BaseWriteAllowed`/`CanWriteTensionParam`、`pending_tension_only_`、`tension_target_seq_`、`ParamWriteGate.group`）、`src/tension_aim.{hpp,cpp}`（`Disabled→Track→Confirm→Hold`、`TensionGateOk`/`TensionArmOnSeqChange`/`TensionArmAllow`、EMA α=0.5、误差比例调速 1.5~10 mm/s、目标超前 25 mm、Confirm 停稳 100 ms+延时 200 ms+3 帧、最多 2 次补调）、`src/hw/host_port.{hpp,cpp}`（`CommitParams` 透出 `tension_seq`）、`src/hw/launcher_hw.{hpp,cpp}`（`latch==Latched` 门控、单次武装、门控下降沿且 `pitch_rate==0` 时 `HoldPosition()+Reset()`、输出改 `TrackRamp`/`HoldPosition`）、`test/host_test.cpp`（更新 `TestFiveQ` + 新增 `TestFiveR`））。未改安全/流程/模式/遥测协议/视觉/RS485 驱动。
- 关键行为：非零 `48` 只允许手动 Aim+Latched，`48=0` 停止与 `49/50` 只需基础空闲门控（任意锁止可写），普通参数在 Latched 仍拒；`CommitSwap` 支持 `pending_tension_only_`；仅写 48 递增序号，序号变化才 `Reset+重新武装`，门控不满足立即清武装，切回 Aim 组不自启动需重新应用；门控为 pitch 已装已回零、手动 Aim、`pitch_rate==0`、`latch==Latched`、流程空闲、`!SliderMustHold`、无故障/急停/比赛接管/离开手动、遥控在线、`48>0&&50>0`；`Track/Confirm` 测力无效/过旧>500 ms/无新双站样本>1200 ms `SensorStale`，总超时 25 s `Stopped`，Hold 不追蠕变。
- 验证：`host_test.exe` PASS `1535229 checks`（5q 1535123，+106，含 `TestFiveQ`/`TestFiveR`，覆盖 `TrackRamp`、白名单、连续闭环仿真 164.8→179.5 N 无顿挫无超调/不追 −3 N 蠕变/15 m 顶 +95 mm `LimitHit`/`SensorStale`/25 s `Stopped`/单次武装）；`hx711_port_test.exe` PASS `2193`；纯逻辑依赖检查零输出；`cmake --build --preset debug -j 1` 零错零模块警告（构建前删旧 `app_main` 及模块 obj 强制重编）；RAM `35752 B`/FLASH `266068 B`；ELF SHA-256 `6ed7ea2a5b4e7aa62a8e716fa2849ceab7e1fcdf71bda9ad297452293ac23644`（9,947,776 B）、`DevC.bin` 266,068 B SHA-256 `6bcf30de229cba53b77f475b7d0d7e461b1a6fa99917c90a756170efe52a1885`；DartStudio unittest 13 OK、`node --check` 通过。
- DartStudio（仅 `web/index.html`，`style.css` 未改）：`computeTensionGate` 8 项（手动模式/瞄准组左拨杆上/pitch 摇杆回中 `|rc_right_y|<=0.05`/已上膛锁止 `latch_state===1`/pitch 已回零/无故障无急停非比赛占用/流程空闲/滑块未托持）；`applyTensionTarget()` 入口复查门控，不满足只 log 警告不下发 48；停止按钮始终可点；状态徽章改「未启用/连续调节中/终点确认中/已到位/触及软限位/测力失效」；常驻提示更新为「先上膛回顶(latch=1)、手动 Aim 组、摇杆回中，门控全绿后再点应用；切组/退膛/推摇杆立即停且切回不自动启动，需重新应用」。
- 审查：`APPROVED`（主对话独立复核，原派 reviewer bot 因 `upstream_error` 未启动；无 P0/P1），报告 `plans/tasks/5r-tension-control-latched-continuous-review-r1.md`；P2 观察项：武装与提交 10 ms 窗口、UI 摇杆门控比固件死区更严（0.05 vs 0.10，方向安全）、RS485 滞后可能微过冲可在线调小 `ParamId 50`、UI 状态徽章为不改遥测协议下的推断。
- 推送与小电脑同步（2026-12-24）：feibiao main `b391830`（`fix(5r): latched continuous tension control`，含模块 13 文件 + DartStudio `index.html` + `plans/tasks` 4 个 5r 文档；父 `08c5170`）；小电脑 `~/feibiao` 已到 `b391830`，保留本地 6 个修改文件（HANDOFF.md、bridge_agent.py、server.py、transport.py、web/index.html 12 行本地 diff、web/vision.js）与未跟踪 telemetry/records；`GET /` 含 5r 门控项与提示，Chrome 已 F5 刷新；服务 8760/8761/8766 运行、`/api/vision/status` connected、`detected=false`。
- 待用户：烧录 5r BIN（`build/debug/DevC.bin` 266,068 B，1000 kHz `reset halt` 序列；退膛、不带镖、解除储能、手离机构、前方无人；开机 `48=0`、武装清零），然后按定稿 6.3 台架验收：无镖全轴回零→滑块组空上膛 `latch=1`→滑块组 UI「瞄准组」红/应用灰置、写 `48=170` 返回 `FORBIDDEN_STATE`→切手动 Aim 组门控全绿且 pitch 静止不自启动→直输当前均值 ±6 N 连续平滑到位≤±1.5 N、`fault=0`→切组/推摇杆/停止立即停且切回不自启→15.0 m 顶 +95 mm 报 `拉力触限`、`fault=0`，逐发采数落 `records/20261224_5q_tension/`。

2026-12-23 晚补充（场地图纸 / 靶高 / 仰角口径，用户确认）：
- **比赛场地实际距离**：用户提供 2027 场地图纸（保存 `rules/field_2027_dart_targets.png`）。以场地长边为直角边、绿线为斜边：前哨站 `17024−2075=14949 mm`、夹角 10.5° → 直线距离 ≈**15.20 m**（横向偏移 2.77 m）；基地 `25589−2075=23514 mm`、夹角 15.8° → 直线距离 ≈**24.44 m**（纵向偏移 6.64 m，场地中线附近）。完整形态考核细则的“前哨站 16 m 以外 / 基地 25 m 以外”是考核摆靶最小距离门槛，不是比赛场地实测距离。
- **今天中靶靶子的实际位置**：水平距离约 **16.2 m**、靶心离地约 **1.4 m**；出镖仰角确定 **37°**，出镖口离地约 **0.75 m**。不再按“16.0 m（假定）/ 19.4 m（线性外推）”记；`measurements.csv` round 4/5 里旧的 16.0 m 是当时假定值，实际应按 16.2 m/1.4 m 理解。
- **37° 仰角下的弹道反推**（h₀=0.75 m、靶心高 1.4 m）：今天命中 16.2 m 靶心所需初速 ≈**13.21 m/s**，同弹道地面等效落点 ≈**18.05 m**（最高点约 3.97 m、飞行约 1.54 s）。前三轮同为 37° 反推初速：Round 1（地面 21.4 m）≈14.45 m/s、Round 2/3（地面 22.39 m）≈14.79 m/s。三者随拉力降低单调减小但明显**非线性**：用前 3 轮两点做线性外推预测今天等效落地 19.4 m 并不成立（高估约 1.35 m），19.4 m 这个外推值作废。
- **18 m / 20 m 前哨靶所需拉力（同为 37°、h₀≈0.75 m、靶心高≈1.4 m，分段内插初值，误差约 ±5~8 N、pitch ±5 mm）**：
  - 18 m：需初速 ≈13.89 m/s → 左端观测力 ≈**175 N**、右端 ≈**171 N**、pitch ≈**68 mm**；
  - 20 m：需初速 ≈14.61 m/s → 左端观测力 ≈**184 N**、右端 ≈**180 N**、pitch ≈**40 mm**。
  - 口径：左/右端观测力分别记录，不把双端标量和称合力；若前哨靶实际离地高度不同需重算。
- 记录说明：`records/20261223_tension_range/target_distance_estimate.md` 是早先按线性外推写的 19.1~19.7 m 草稿（用户要求撤回高度修正 `2057847`，现为 revert `184f8a9` 后版本），不作为靶距结论；以本节为准。

2026-12-23 **皮筋拉力（N）— 飞镖落点距离（m）测算（第一轮）**：
- 环境：小电脑经以太网 link-local（`fe80::d83c:f9d8:4617:3f34`）SSH 连接；停掉开机自启的 `auto_aim_debug_mpc`+watchdog；bridge（by-id 串口→`/tmp/ttyDartVision`）、BIAO（`exposure=4000/gain=0`，`orientation_yaw=-0.043375` 保持）、DartStudio（8760/8761）已起；全速遥测记录器（50 Hz `TelemetryFast` + `TelemetryEvent`）落盘小电脑 `tools/dart_studio/records/20261223_tension_range/telemetry.jsonl`，并归档到本机 `records/20261223_tension_range/`（`measurements.csv`、`SUMMARY.md`、`telemetry.jsonl.gz` 2.25 MB）。
- 本次靶子未摆、`has_target=false`，视觉不参与；按用户要求不测左右误差；yaw 固定在约 `79.32 rad`；全程 `fault=0`、`homed_mask=31`，每发 `latch` 循环正常。
- 结果（拉力取发射事件前 0.1 s 的 `rs485_l_force_n`/`rs485_r_force_n` 中位数，左/右端观测力分别记录，不称合力）：
  - 第 1 档 `pitch=50.52 mm`（4 发）：左端观测力 `181.8±1.0 N`、右端 `177.2±1.7 N`，落点约 **21.4 m**（用户总述，无逐发）；
  - 第 2 档 `pitch=27.72 mm`（4 发）：左/右端 `188.0/183.8 N`（逐发 189.5/187.5/187.5/187.5、185.4/183.3/183.3/183.3），落点 **22.7/22.3/22.3/22.3 m**（均值 22.40 m）；
  - 第 3 轮为有意重复第 2 档 `pitch=27.72 mm`（4 发）：左/右端 `186.5/183.3 N`（逐发 187.5/185.4/187.5/185.4、183.3×4），落点 **22.65/22.30/22.28/22.25 m**（均值 22.37 m）；同档 8 发汇总 `22.39±0.18 m`（22.25~22.70 m），重复性约 ±0.2 m。
- 两档差值/线性估计（仅 2 个 pitch 点，仅供方向参考）：Δpitch=−22.80 mm，Δ左端力=+5.42 N、Δ右端力=+6.39 N，Δ落点=+0.99 m；dD/dpitch≈−0.043 m/mm，dD/dL≈+0.18 m/N，dD/dR≈+0.15 m/N。
- 缺口：仅 2 个 pitch 档且第 1 档落点为总述值，不足以拟合可靠曲线，建议后续补 2~3 档（更低和更高拉力区，注意皮筋/机构安全上限）；未测横向偏差；新 `orientation_yaw` 的落点回中尚未实打验证；未记录初速/飞行时间/温度/电池电压。任务 35 已按用户“汇总”收尾。
- 用户 2026-12-23 补充观察：**第二发飞镖放置位置也有点偏右**。当前 5n 的 `kLoadAngle=+2.2°`（由 12-20 的 +2.5° 左移 0.3° 修正第 3 发偏右）对所有 `LoadSteps` 共用；本次第 2 发落点距离与第 3/4 发一致（22.30 vs 22.30/22.28/22.25 m 等），未见距离异常，但未摆靶无法量化横向偏差。待后续现场确认：是整体放镖位仍偏右（继续微调 `kLoadAngle` 向左），还是第二发走位/回差与第 3/4 发不同（例如第二发不经镖座取镖路径、摆臂接近方向不同）；调整后需同时复核第 3/4 发嵌入与落点。
- 2026-12-23 傍晚（放靶后）：BIAO `detected=true`、`flags=7`、`yaw≈0.007°`；用户又发射到 `shot_number=16`（查询时板：`pitch≈95 mm`、`yaw_target≈109.48 rad`、`mode=2`、`fault=0`、`latch=1`、`darts=4`、`homed=31`；这段在全速记录器停止后发生，无遥测原始记录）。用户反馈**落点向右偏约 10 cm**，并问为何自动连发发间视觉没修正。原因确认：5n `LauncherHardware::UpdateVisionAim()` 门控含 `!sequence_.Busy()`，四发连发期间流程持续 busy → 视觉状态机被 Reset；每发 `FireSteps` 的 `Aim` 步 `Condition::Aimed` 只判 `io_.Aimed()`（yaw/pitch 电机 Settled），不看视觉。只有手动 Aim 组或流程空闲（自动档待机）时视觉才步进；因此发间不会自动修正。用户 2026-12-23 确认整体偏右后已应用重标：`orientation_yaw` 由 `-0.043375` 改为 **`-0.037125 rad(-2.127°)`**（备份 `/tmp/camera_calibration.yaml.bak_*`）并重启 BIAO；重启后 `yaw≈-0.01°`、`direction=0`、`flags=7`。随后 `yaw_target/yaw_pos` 走到 `126.70 rad`（接近 + 软限位 `129.97 rad`，余量约 3.3 rad），之后 BIAO 检测不到靶（`detected=false`，画面仅暗室架子、无绿灯）而停止视觉步进；查询时 `shot_number=20`、`darts=0`、`pitch≈95 mm`、`fault=0`、`latch=2`、`homed=31`（shot 13~20 在全速记录器停止后发射，无原始遥测日志）。要“每发前自动视觉对中”需改固件，已启动任务 5o（item 36）：A 版 `plans/tasks/5o-auto-salvo-vision-aim-proposal-main.md` 已存在，已派 planner 独立出 B 版。

2026-12-21 **真实 BIAO 联调 + 遥控器四发连发记录（先记录不修改）**：
- 环境：小电脑经 Windows ICS 以太网（Windows `192.168.137.1`、小电脑 `enp3s0 192.168.137.186`、GitHub 通）；BIAO `send_mode=always`、相机 `exposure=4000/gain=0`（`50000/gain 10` 时绿靶过曝导致 `detected=false`，改回 `4000/0` 后检测恢复；画面背景很暗但绿靶可检测）；`bridge_agent.py --port /dev/serial/by-id/... --vision-pty /tmp/ttyDartVision`；DartStudio `127.0.0.1:8760/8761`；`auto_aim_debug_mpc` 与 `run_auto_aim_debug_mpc_watchdog.sh` 必须停掉（会抢 `/dev/ttyACM0`）。
- 视觉链路实测：BIAO `detected=true`、`tx_state=1`、`yaw≈-0.12°→-0.01°`、`direction=0`；C 板 `telemetry_vision` `flags=7`（online+has_target）、`state=1`、`yaw_deg=-0.117°~-0.007°`、`age_ms=0~100`、`rx_ok` 递增、`rx_crc_errors=0`、`t_offset=0`、`dir_sign_mismatch=false`；板子 `VisionYawGain=945`（default=current）、`param_schema_hash=2350189297`。
- 闭环验证：手动 Aim 组、目标偏置约 -0.12° 时，一次视觉步进把 `yaw_target/yaw_pos` 从 `31.56 rad` 拉到 `29.68 rad`（约 -1.88 rad），收敛后 `yaw_target=yaw_pos=29.6806`、`yaw_deg≈-0.01°`、`direction=0`、`fault=0`。
- 遥控器自动四发连发（5n 镜像）：4 发全部发射，`shot_number 0→4`、`darts 4→3→2→1→0`、`fault=0` 全程、`homed_mask=31` 保持至结束、结束时 `latch_state=2`、`step_id=0`（空闲）；发射间隔约 20~47 s（首发后用户切回手动 Aim 组时视觉把 yaw 由 29.68 调到 27.79 rad；其余 3 发连续完成）。注意：5n 固件在自动连发流程忙期间不跑视觉闭环，发间不会自动用视觉修正；要每发自动修正需另改固件。
- **落点记录**：用户 2026-12-21 目测四发落点偏差约 **55 cm**（此前 12-20 记录为四发均偏左；方向与精确值待复核）；**只记录，不修改** `orientation_yaw=-0.0215 rad(-1.23°)`。候选（未应用）：若为偏左 55 cm，δ=0.55/16=0.034375 rad≈1.97°，`orientation_yaw_new=-0.0215-0.034375≈-0.055875 rad(-3.20°)`。
- **不归零进入下一轮四发**：先按四发位摆好 4 发实体镖（发射座、磁铁预持位、右镖座、左镖座各一发）；自动档（右拨杆上 R=U）拨轮负向到底保持 2 s（`reset_inventory`，单拍；要求无故障、流程空闲、非比赛接管、无轴回零中；当时 `fault=0`/`homed_mask=31`/idle 满足）→ 库存恢复 4 发满装（`darts=4`）；随后左拨杆中→下触发 `salvo`（因 `latch=2` 且 `Seated()` 为真，流程自动先上膛再打 4 发）。**不要断电/复位**（会丢回零）；只要 `homed_mask=31` 保持、无故障就不需要重新回零。若切换手动 Aim 组对中，注意自动→手动会停掉正在跑的连发流程。
- 小电脑 2026-12-21 21:34 左右曾重启（uptime 约 2 分钟），C 板随之复位、`homed_mask` 变为 16（仅 arm）；重启后 `auto_aim_debug_mpc`+watchdog 自动拉起占串口，已再次停掉并重拉 BIAO/bridge/DartStudio，随后用户重新回零到 `homed_mask=31`。
- **2026-12-21 21:49~21:52 第二轮四发（板 21:47 复位并回零后）**：`shot_number` 重置后 0→4、`darts 4→0`、`fault=0` 全程、`homed_mask=31`；第 3 发（t≈224.9 s）与第 4 发（t≈245.8 s）发射瞬间视觉 `yaw≈-0.011°/+0.056°`、`direction=0`、`flags=7`，`yaw_target=yaw_pos=21.344 rad` 稳定无漂移；第 2 发后 199~212 s 切手动 Aim 时视觉曾把 yaw 从 24.509 步进到 21.344 rad。用户反馈：**第 3、4 发距离已够（5n 装填热修生效），但 yaw 仍有约 35 cm 偏差**。用户 2026-12-21 确认方向：**绿灯面向射手，落点在靶子左手边（偏左 35 cm）**。按 16 m 折算 35 cm≈1.25°，与尚未重标的 `orientation_yaw=-0.0215 rad(-1.23°)`（16 m 约 34.3 cm）量级吻合，判断为**固定零偏/标定偏差**而非闭环收敛或发间漂移。用户 2026-12-21 确认方向后同意修改：已将小电脑 `BIAO/config/camera_calibration.yaml` 的 `orientation_yaw` 由 `-0.0215` 改为 **`-0.043375 rad(-2.49°)`**（备份 `/tmp/camera_calibration.yaml.bak_*`）并重启 BIAO；重启后自动闭环把 yaw 从 `24.568 rad` 步进到 `4.722 rad`（Δ≈-19.85 rad，接近预期 -20.7 rad），收敛后 `yaw_target=yaw_pos=4.7218`、视觉 `yaw≈-0.01°`、`direction=0`、`flags=7`、`fault=0`、`homed_mask=31`、`darts=0`、`mode=2`；待实打一发验证落点是否回到靶心。
- 第二轮结束后用户已用自动档拨轮向下 2 s 重置库存：t≈266.8 s 事件 `(darts=4, shot_number=4)`；随后约 t≈414.6 s 开始新一轮（shot 5 at 414.6 s、shot 6 at 437.8 s），说明不断电重置 4 发 + 连发流程可用。

2026-12-20 **任务 5n（装填放置热修：第 2 发掉镖 / 第 3 发摆臂偏右）**：
- 背景：2026-12-20 四发连发实车（日志 `Downloads/salvo_4shot_monitor_20261220.json`）发现：第 2 发放置时发射机构偏高一点导致没放上去掉镖（t≈15.36 切手动）；第 3 发（右侧镖座预取）放置时 6020 摆臂整体向右偏一点导致飞镖没嵌入发射机构滑槽（t≈48.68 切手动）；两次切回自动重装后均成功发射、无 fault。定位嫌疑：`装填：慢慢抬升到磁铁正下方` 判据 `SliderAt(kLoadPosition, kSliderTolerance=3 mm)` 允许数 mm 高度误差且 `kLoadPosition=-0.15760 m` 为旧平均值；`装填：摆臂回 +2.5°` 写死，`MoveTo` 到位阈值 `kArmMoveTolerance=0.3°` 且总从右侧摆过来会停在目标右侧 0~0.3°、`ArmAt` 允许 `kServoTolerance=1.5°`。
- 实施（模块提交 `c9d8eb7` `Tune reload placement height and arm load angle`，4 文件 `+23/−22`）：`src/dart_params.hpp` `kLoadPosition` `-0.15760→-0.15820 m`（降 0.6 mm）；新增 `constexpr double kLoadAngle = Radians(2.2)`（由 +2.5° 左移 0.3°）；`launch_sequence.cpp` 放镖/摆回目标与步骤名改用 `kLoadAngle`（`装填：摆臂回 +2.2°`、`取镖：摆回 +2.2°`）；`test/host_test.cpp` 同步断言；`README.md` 同步当前标定值。`kCrankPulseSeat=1575 µs` 暂未重标。未改安全/流程逻辑/遥测/5m 参数。
- 验证：`host_test.exe` PASS `1534997 checks`（较 5m 阶段 5 的 1535010 少 13，系 2.5°→2.2° 使摆臂仿真到位路径略短；无语义删减）、`hx711_port_test.exe` PASS `2193`、纯逻辑依赖检查零输出；`cmake --build --preset debug -j 1` 零错，RAM `35568 B`/FLASH `258284 B`，`app_main/launch_sequence/launcher_hw/vision_aim` obj 22:21 重编；ELF SHA-256 `f0934f80aec50b4e72a6e9192b6e099d0e975232c885c1037e0ba2fad4587eb3`（9683932 B，22:21:55）。
- 烧录波折与恢复：首次烧录失败后板卡在 HardFault 双异常 lockup（`OpenOCD 2000 kHz program` reset halt 超时、FPB/内存随机写失败）；`adapter speed 100` + `init; halt; flash write_image erase DevC.bin 0x08000000; verify_image DevC.bin 0x08000000; reset run; shutdown` 成功写入并 verify 258284 字节（此前 `stm32f4x mass_erase 0` 已擦除）。之后烧录用 **100 kHz + halt/bin 序列**最稳。
- 状态：已烧录上板，待四发连发复测；若仍偏高/偏右按 0.3~0.5 mm / 0.1° 步进再调。未实车验收。

2026-12-20 **任务 5m（视觉 yaw 增量闭环瞄准接入）**：
- 背景：5k 只读视觉接入后，视觉组交接要求下一步让视觉真正驱动 yaw；原 `SetYaw()` 无任何流程调用，yaw 首次由程序化目标控制。定稿 `plans/tasks/5m-vision-yaw-aim-final.md`（A 版 `5m-vision-yaw-aim-proposal-main.md` + planner B 版 `5m-vision-yaw-aim-proposal-planner.md` 合稿），审查报告 `plans/tasks/5m-vision-yaw-aim-review-r1.md`（轮次 1 `APPROVED`）。
- 实施（模块本地提交 `51cc93e`，9 文件 `+1034/−4`，工作区干净）：新增纯逻辑 `src/vision_aim.{hpp,cpp}` 五状态机 `Disabled/WaitSettle/WaitDelay/Collect/Hold`；`LauncherHardware::UpdateVisionAim()` 在 10 ms 控制块 `sequence_.Tick` 之前调用，门控 = yaw 已回零未在回零、手动仅 Aim 组且 `yaw_rate==0` 或自动模式、无故障/急停、`remote_online || match_override`、`!leave_manual`、`!sequence_.Busy()`；停稳连续 100 ms 后等 `Clamp(t_offset+50,100,400) ms`，收 3 个 `rx_ok` 新帧（≤600 ms）取平均；`|avg|≤容差 && direction==0` 才判 `aligned`，`direction==0` 但超容差仍用 yaw 精调；单步 ≤3° 视觉误差、最多 3 次修正、0.30° 再捕获滞环；同向顶软限位/等停稳 >8 s 只 `give_up_` 保持不报故障；视觉离线/无目标/`dir_sign_mismatch` 保持当前目标、绝不触发 `SafetyFault`；动作走 `RampTo(target, kVisionYawSpeed=kYawCenterSpeed)`（非阶跃 `SetTarget`）；`CommitParams` 参数版本变化时 Reset；3 条 ≤64 B 边沿日志（未标定/到位/停止）。参数 `ParamId 45 VisionYawGain`（有符号，输出轴 rad / 视觉 rad，初版默认 0 = 未标定不驱动，范围 -3000..3000；2026-12-20 台架标定后阶段 5 提交 `68fee8c` 已把默认改为 **945.0**）与 `46 VisionAimTolerance`（默认 0.15°，0.0005..0.0175），DartStudio 在线调参动态显示；不改 `Safety/FireBlocker/SliderMustHold/LockOpenAllowed/Aimed/LaunchSequence/MatchFlow/ModeLogic/MotorAxis` 与遥测布局（`TelemetryVision` 26 B/`TelemetryFast` 103 B/`TelemetryEvent` 50 B/`Dart vis` 行不变）。`README.md` 同步视觉瞄准、参数与台架步骤。
- 验证：`host_test.exe` PASS `1535009 checks`（新增 `TestFiveM`，5k 为 1534902）、`hx711_port_test.exe` PASS `2193`、纯逻辑依赖检查零输出；`cmake --build --preset debug -j 1` 零错、模块零新警告，`app_main.cpp.obj`/`launcher_hw.cpp.obj`/`tunable_params.cpp.obj`/`vision_aim.cpp.obj` 重编，`text 257720 / data 552 / bss 100552`（RAM `35568 B` / FLASH `258284 B`）。ELF：worker 19:42 构建 `306dec1b13d4eca25ac745f715700e10d19f9f91d6da29e498a0f59fb0e03c5a`，reviewer 19:53 独立重建 `0f2fa8256ef6ab7b4a3ea552e1fe7da527b86eb85e8ea1fe4238a788ed77d2d0`（text/data/bss 相同、哈希不同；以提交 `51cc93e` + 烧录时 `build/debug/DevC.elf` 当前哈希为准）；reviewer 轮次 1 `APPROVED`（含独立复跑）。
- 阶段 5（2026-12-20，提交 `68fee8c` `Set calibrated vision yaw gain default 945`，3 文件 `+23/−18`：`dart_params.hpp` 默认 945、`TestFiveM` 断言、`README.md`）：`host_test.exe` PASS `1535010 checks`（较初版 +1）、`hx711_port_test.exe` PASS `2193`、纯逻辑依赖检查零输出、`cmake --build --preset debug -j 1` 零错且 `app_main/launcher_hw/tunable_params/vision_aim` obj 重编（21:10），`text 257720/data 552/bss 100552`（RAM `35568 B`/FLASH `258284 B`）；最终 `DevC.elf` SHA-256 `75f91797d469a36ffc98f5215a328c9feec03f3f3eb29b7fcb6a3c47a8a61ce2`（9683272 B，21:10:39）；reviewer 轮次 2 `APPROVED`（报告 `plans/tasks/5m-vision-yaw-aim-review-r2.md`）。
- 台架实测（2026-12-20，16 m 固定靶，BIAO→bridge `--vision-pty`→C 板 5m 初版；完整记录 `tools/dart_studio/records/20261220_16m_baseline/`）：第 1 轮写 `kVisionYawGain=+100`，`V0=0.047184 rad(2.7035°) dir=1`、`P0=81.7190 rad(13.006 rev)` → 3 步后 `V1=0.033705 rad(1.9312°)`、`P1=94.4578 rad`，`gain=ΔP/(V0−V1)=12.7388/0.013479=+945.1`（模型 `949.5·cosψ≈945` 吻合，方向正）；移靶对中后写 `+945`：正向点开峰值 `V=+1.899°`、`P=-31.063 rad` → 收敛 `V=+0.017°`、`yaw_pos≈0.38 rad`、`dir=0`、日志 `视觉瞄准: 到位 yaw=0.02deg`；反向峰值 `V=-2.165°`、`P=+35.046 rad` → `V=-0.0088°`、`yaw_pos≈0.3926 rad`、`dir=0`、`到位 yaw=-0.01deg`；两次 `fault=0`。安全项：SIGSTOP BIAO 2.5 s → `on=0 st=1 age=2378ms`、`0x12 flags=2`、`yaw_target/yaw_pos` 保持、`fault=0`，SIGCONT 后恢复 `on=1 age=88ms flags=7`；经 PTY 注入 `state=1 yaw=+0.060 rad(3.44°) direction=2` → `0x12 flags=15`（`dir_sign_mismatch`）、目标保持、`fault=0`，恢复 BIAO 后 `flags=7`。注意 `dir_sign_mismatch` 判定有 `kVisionDirDeadbandRad=2°` 死区，`|yaw|≤2°` 的错向帧不判矛盾、按 yaw 值处理（协议既定）。`orientation_yaw` 仍为 `-0.0215 rad(-1.23°)`，因靶已移到绿线交点、`yaw_pos≈0` 时 `yaw≈0`，暂不改；物理炮筒零偏仍建议补一次核对/实打。
- 边界/状态：最终镜像（默认 945）已构建并过审但**尚未烧录**；板上为 5m 初版（默认 0）且 RAM 中 `VisionYawGain` 当前为 `+945`，重启会回 0，需烧 `68fee8c` 最终镜像固化；未实车；尚待：目标偏 ±280 mm 再捕获（可经 PTY 注入 `+0.64°` 帧模拟或物理移靶）、坏 CRC 直测（可选，5k 台架已覆盖）、`orientation_yaw`/炮筒物理零偏核对、25 m 与实车验收；仍未 push origin、未同步 `xrobot-local`、未推 `li718peizhe/feibiao`。
- 视觉组 2026-12-20 回复核对：BIAO `yaw=-(x_target-cx)/fx + orientation_yaw` 是相对相机光轴（标定为炮筒正前方）的绝对角度偏差（左正右负、不是两帧差分），**前提是相机装在随 yaw 旋转的炮筒/发射架上，需现场转发射架确认画面跟着转**；若相机固定在底座，5m 增量步进会一路推到软限位，必须改为绝对位置控制后再用。BIAO 实际方向阈值是 `alignment_threshold_rad=0.002`（0.115° 进入）、`alignment_hold_threshold_rad=0.0045`（0.258° 保持）、稳定 1 s 才发 `direction=0`（不是 ±2°）；建议视觉组把 hold 收到约 `0.0026 rad`（0.149°）与固件 `direction==0 && |avg|≤0.15°` 判据对齐。`orientation_yaw=-0.0215 rad(-1.23°)` 必须现场重标，否则 `direction==0` 时炮筒会偏约 1.2°。`t_offset` 恒为 0 是配置 `serial.timestamp_offset: 0.0` 而非大端错误（结构体小端 packed、`timestamp_ms` 为发送时刻 `u32 LE`）；固件延迟取 `max(100 ms, t_offset+50)`，当前即 100 ms。实测噪声 std 0.0046°/峰峰 0.033°、1 px=0.00346°、15~17 Hz；25 m 靶约 57 px 面积仍够但亮度/HSV/曝光需现场调。BIAO 经 `bridge_agent --vision-pty` 实际接入已在 5k 板验证：`Dart vis on=1 st=1 yaw=0.0528 dir=1 age=29ms ok=1110 inv=0`、DartStudio 0x12 一致；BIAO 固定 always（`send_mode` 参数代码未实际使用），`direction=0` 时仍持续发 `state=1` 帧；`auto_aim_debug_mpc` 与 `run_auto_aim_debug_mpc_watchdog.sh` 会抢 `/dev/ttyACM0`，联调前必须停。台架视觉侧准备：16 m 固定靶（当前偏左 3.03°）、`serial.enable=true`、`device_name=/tmp/ttyDartVision`、`serial.debug=true`、`debug.display_mode=none`。

2026-12-15 **任务 5k（视觉协议 v1.1 修订 + 电控只读视觉帧接入 + DartStudio 视觉显示）**：
- 背景：视觉与 Linux 小电脑已上车；用户电脑不能接 C 板 USB 串口，以后只能通过小电脑上的 DartStudio 看状态。用户对视觉协议 v1.0 的评审：示例 1 `yaw` 的 `6D E0 07 3F` 实为 0.5308 rad（2.5° 精确值应为 `C2 B8 32 3D`，字面 0.04363 为 `5F B5 32 3D`）、`t_offset` `00 64` 是大端（小端 100 应为 `64 00`）、`timestamp` `00 12 34 56` 实为 1446253056 不是 1446048256、示例无 CRC；`detected` 模式与 >100 ms 超时自相矛盾；示例接收代码 `read(16)` 无帧同步；单字节 `0xA5` 帧头无 len/cmd_id/seq 且无下行回传当前 yaw。
- 定稿 `plans/tasks/5k-vision-protocol-integration-final.md`（A 版 `5k-proposal-main.md` + planner B 版 `5k-proposal-planner.md` 合稿）。产出：
  - 新增 `plans/vision-protocol-v1.1.md`：修正示例（有目标 2.5°：`A5 01 C2 B8 32 3D 01 00 00 12 34 56 64 00 9A 8A`；字面 0.04363 版 `A5 01 5F B5 32 3D 01 00 00 12 34 56 64 00 8F 74`；无目标：`A5 00 00 00 00 00 00 00 00 12 34 56 00 00 58 87`）、勘误表、推荐 `always` 模式 + C 板 200 ms 离线、逐字节滑窗状态机参考代码、单口共存说明、附录 v2.0 草案（双字节帧头/len/seq/下行帧待视觉组会签）；v1.0 原件与 Downloads 原件未动。
  - 固件：新增纯逻辑 `src/vision_frame.{hpp,cpp}`（`VisionFrame`/`VisionSnapshot`/`VisionTracker`、`DecodeVisionFrame`/`EncodeVisionFrame`，校验字段边界/NaN/±π、ms 回绕、`dir_sign_mismatch` 诊断）；`host_protocol.{hpp,cpp}` 新增 `TelemetryVision=0x12` 26 B 消息（`board_ms/yaw_rad/vision_ts_ms/t_offset_ms/age_ms/rx_ok/rx_invalid/rx_crc_errors/flags/state/direction/distance_mode`），`TelemetryFast` 103 B / `TelemetryEvent` 50 B 长度不变，只复用 `safety_flags` bit8=vision_online / bit9=vision_has_target；`HostFrameParser` 增孤立 0xA5 提前重同步；`host_port` 消费 `Result::Vision` 并以 100 ms 心跳 + 新帧 ≥50 ms（最高 20 Hz）推送 0x12；`launcher_hw` 置 `safety_flags` 视觉位并在非静音 `OnMonitor()` 增 `Dart vis on= st= yaw=(deg) dir= dist= toff= age= ok= inv=` 行；`test/host_test.cpp` 增 `TestFiveK()`；`README.md` 同步；新增 `tools/fake_vision.py`（`--selftest`/`--dry-run`/`--port`/`--fps`/`--send-mode`/`--wave`/`--inject-noise`/键盘交互）。
  - DartStudio：`protocol.py` 增 `TELEMETRY_VISION=0x12`、`build/decode_vision_frame`、`decode_telemetry_vision`；`server.py` 广播 `telemetry_vision`（含 yaw_deg/方向/距离名）；`bridge_agent.py` 增可选 `--vision-pty`（默认关闭；独占 `/dev/ttyACM0`，给视觉进程建 PTY，对视觉 `0xA5` 帧与 Studio `0xAA 0x55` 帧用同一写锁整帧原子写入）；`web/index.html` 顶栏 `VIS` 状态胶囊 + 「实时遥测」页视觉输入卡片 + 示波器「视觉 / Yaw」预设；补齐 `test_protocol.py`/`test_sessions.py` 视觉用例。
- 验证：`host_test.exe` PASS `1534902 checks`（5k 前 1534837，+65，含 TestFiveK）、`hx711_port_test.exe` PASS `2193`、纯逻辑依赖检查零输出；固件 `cmake --build --preset debug -j 1` 零错、新增代码零警告，`app_main.cpp.obj`/`host_protocol.cpp.obj`/`vision_frame.cpp.obj`/`host_port.cpp.obj`/`launcher_hw.cpp.obj` 重编，RAM `35448 B`（`27.04%`）/ FLASH `254420 B`（`24.26%`），`DevC.elf` SHA-256 `98b86904280d6b7d5553cf6aab3848bfdf8f29335a2562512bb8d1b407692141`；DartStudio unittest `18 tests OK`，`scope.js` 与内联 JS `node --check` 通过；`fake_vision.py --selftest` 返回 0、`--dry-run` 首帧与 v1.1 示例 1 逐字节一致；reviewer 第 1 轮 `APPROVED`（含独立复跑）。
- 边界：仅只读接入；不改 16 B 上行格式、不做下行、不接入 yaw 闭环/安全状态机；固件改动已于 2026-12-19 在模块仓库本地提交为 checkpoint `c0efe56`（`snapshot/local-working-copy`，未 push origin、未同步 `xrobot-local`）。2026-12-19 用户在小电脑上抓取的 `/dev/ttyACM0` 串口日志含 `Dart vis on=0 st=0 yaw=0.0000(0.00deg) dir=0 dist=0 toff=0 age=65535ms ok=0 inv=0`，确认板上已是 5k 镜像（5k 含 5j 全部改动）；当时 `mode=0 fault=遥控器离线 darts=4 home=0/0/0/0 latch=0`、`yaw span=0.000rev`、视觉未发帧（age 65535 ms）、右拉力 `raw=0 age≈2062 s` 无更新、RS485 双站 `new=1` 且 `err=3`。视觉侧已交接出去：同日把 DartStudio 5k 版、`tools/fake_vision.py`、`plans/vision-protocol-v1.1.md`、5k 三份任务文档与整个模块源码推到 `li718peizhe/feibiao` main（`02e0f68`、`f33cc9e`、`dc2ba04`、`c6f1689`）；2026-12-19 起主对话只负责嵌入式工程（视觉任务与全部上位机相关代码归视觉组维护，已全部上传到 feibiao）。
- 状态：代码/测试/构建/审查完成，待台架/上车实测（`fake_vision.py` + DartStudio `VIS` 胶囊/卡片/示波器、停发约 200 ms 变离线、坏帧后自恢复；真实视觉 `always` 模式经 `--vision-pty` 接入后核对 `yaw/t_offset/rx_ok/rx_crc_errors/dir_sign_mismatch` 与视觉 `[TX]` 日志一致）。

2026-12-15 **任务 5j（四发半自动/连发换弹闭环 + 故障/超时蜂鸣器报警）**：
- 定稿 `plans/tasks/5j-four-dart-reload-closure-final.md`（A 版 `5j-proposal-main.md` + planner B 版 `5j-proposal-planner.md` 合稿）。根因：四发满装第 1、2 发用发射座/磁铁预持镖；第 2 发后首次去右镖座取第 3 发，`launch_sequence.cpp` 6 处自动摆臂步骤仍用 `kArmTimeout=3 s`，实车爬坡+静摩擦触发 `步骤超时`，`Fail()` 覆写步骤名且断力后摆臂重力下坠（19:00:33 日志 `darts=2, latch=2, arm=13.10°, fault=步骤超时`）。
- 实施：全部 7 处 `Action::Arm` 步骤统一 `kFetchArmTimeout=6 s`（`kArmTimeout` 常量不动，保持既有断言）；`ExpandLoad()` 取镖后直回 `+2.5°` 并区分 `"取镖：摆回 +2.5°"`；新增 `FaultStep()` 与 `ClearReloadState()`，`Fail()` 留存原步骤名，`CommandLoad()` 置 `cocking_` 供 `Settlement` 不中途取消；`ModeLogic`/`MatchFlow` 新增自动档拨轮负向 2 s `reset_inventory`（`Takeover()`/`AutoHomeStart()` 隔离）；新增纯逻辑 `src/buzzer_pattern.{hpp,cpp}`，`LauncherHardware`/`DartLauncher` 增加 `LibXR::PWM& buzzer_pwm` 接入 `pwm_tim4_ch3`，故障非阻塞间歇鸣叫（`1500 Hz`/`0.005F`/`200 ms` 响/`300 ms` 停，`ever_ready_` 门控避免台架离线长鸣），故障上升沿打 3 条 `<64 B` 日志（故障/失败步/`d/l/a/tg/st/t`）并在监控打印 `Dart fail_step=`；`launcher_hw.cpp` 接入不断电重置 4 发（`ResetFull()+ClearReloadState()`）、3c `auto_cock` 在 `!Seated && darts>0` 调 `CommandLoad()`、`prepare_request`/`salvo` 补齐空弹与门控告警；`artisans_dart.yaml` 增加 `buzzer_pwm: pwm_tim4_ch3`，`User/xrobot_main.hpp` 离线生成（digest `7c33493b3492bc2246e237c7d4d3ca5e522d9183430f2d38875a0092b1d9f150`，`xrobot.lock` 未改）；`README.md` 同步四发操作、蜂鸣器、重置手势、6 s 超时与 3c 说明。
- 验证：`host_test.exe` PASS `1534837 checks`（`-Wall -Wextra -Werror`）、`hx711_port_test.exe` PASS `2193`、纯逻辑依赖检查零输出；固件 `cmake --build --preset debug -j 1` 零错，RAM `35400 B`（`27.01%`）/ FLASH `252692 B`（`24.10%`），`app_main.cpp.obj` 及全部改动对象重编；`DevC.elf` SHA-256 `82106ef60215125638b1e81c217acbc1d19ab9a2078ef522659c1c2a43f39522`；reviewer 第 1 轮 `APPROVED`（含独立复跑）。
- 状态：代码/测试/构建已完成，用户 2026-12-19 确认已烧录，待实车验收；重点看第 3/4 发不再 3 s 超时、故障蜂鸣器与 `fail_step`、自动档拨轮向下 2 s 重置 4 发。

2026-12-14 **任务 5i（推杆 PWM 换口到第 1 列 C1 / TIM1_CH1）**：
- 定稿 `plans/tasks/5i-crank-pwm-tim1-ch1-final.md`。`artisans_dart.yaml` 的 `crank_pwm` 由 `pwm_tim8_ch3` 改为 `pwm_tim1_ch1`（C1/PE9，与电磁铁共用 TIM1，锁止仍独占 TIM8），保持 `kCrankPulseRetracted=2500 µs`；`MagnetPort` 增加 `configure_pwm` 参数消除 TIM1 重复 `SetConfig`；`User/xrobot_main.hpp` 离线生成（digest `a6994d6c94a6c83e2a29ab01fe97a48616a4ab102414778e49c6a3c97c0f687b`，`xrobot.lock` 未改）。当轮主机测试 `1534764 checks PASS`、纯逻辑依赖零输出、固件构建通过，`reviewer` `APPROVED`；当轮 ELF `ce6c51e1...` 已被 5j 镜像取代。待实车确认推杆 C1 接线后无抽搐。

2026-12-14 **任务 5h（重启后锁止未知解耦与按需补回零）**：
- 定稿 `plans/tasks/5h-restart-latch-probe-home-final.md` 经用户确认后由主对话在 `dart-fw/Modules/local/DartLauncher` 增量实施（未跑 `xrobot setup --update`）：`LaunchSequence` 新增独立 `CommandProbe()` / `Probing()`，`probing_ || decocking_` 仅要求 `slider_homed` 放行，独立探测判 `Released` 时先开爪再以 `kLoadRiseSpeed` 慢升回停靠位不自动上膛；`LauncherHardware::Cock()` 按退膛 / 独立探测 / 上膛分级校验并输出缺失轴简码与 `latch` 状态；`StartHome(Aim)` 及 4k 联动回零改为补回零优先（仅补未回零轴/组，全已回零时保留整组重回零）；`MatchFlow`、`SliderMustHold`、`FireBlocker` 红线不变。
- 离线验证：主机测试 `1534764 checks PASS`（`-Wall -Wextra -Werror`，含 `TestFiveH()` 及回零后退放开电流上限单测），纯逻辑依赖检查零输出；固件 `cmake --build --preset debug -j 1` 通过且确认 `app_main.cpp.obj` / `motor_axis.cpp.obj` 重编，RAM `26.97%`（`35344 B`）/ FLASH `23.57%`（`247140 B`）；`reviewer` 轮次 1 独立审查 `APPROVED`（5h 镜像 SHA-256 `021968c18fdbe83e8fc1d75a873591f4dd084d80e7c6c326f2cb3a33f7c3fc4e`）。随后已按用户确认将 `launcher_hw.cpp` 开机库存切回四发 `ResetFull()`，并修复 `MotorAxis` 在 `HomeState::Retreating` 后退阶段放开电流上限至 `config_.current_limit`（`pitch` 为 `1738`，寻端 `Seeking` 顶挡块仍保持 `869`），5h 当轮后续 `build/debug/DevC.elf` SHA-256 为 `8baa5028fb15c7e8789d4ee4c003c7587d4456e5fac8f24f5318917f454d242f`。适配层与实车退让待验收。

2026-12-11 **5f / 5g 交接补记**：
- **5f 仅舵机防抽搐修复**：`Cancel()` / `Fail()` 冻结推杆估计位置；硬件 `StopMotors()` 与非流程运行状态下的输出使能下降沿冻结锁止、推杆及原始脉宽目标，不改写 `latch_state`；普通流程的无力暂停保留原目标以支持恢复。`ServoPort` 新增 `configure_pwm`，推杆跳过共用 TIM8 重复配置，未标定锁止首次唤醒也不再重配 TIM8。reviewer 轮次 1 为 `APPROVED`，当轮主机测试 `1534708 checks PASS`、固件构建通过且 `app_main.cpp.obj` 重编；当轮 ELF SHA-256 为 `645a719c2ca88deba55caf36b219fee1d6d959e54dcbf8617ec9cfa926601d09`。
- **6020 堵转放宽已撤回**：试用 `1.6 A / 3.5 s` 后，大惯量反向小杆量模型峰值达到 `4.79 × rate`，未通过原动态回归；未保留放宽后的参数或放松后的断言。当前仍为凉态 `1.2 A`、堵转计时 `2.0 s`、`50–65 °C` 降额至 `0.85 A`。因此不能将 5f 记为已解决 6020 推不动。
- **5g 半自动全流程**：用户确认“一次准备，逐次手动发射，发射后自动换弹上膛”，并授权主对话直接修改发射/控制状态机。新增 `prepare_request`、双目标自动归零协调及 `CommandFireAndReload()`：准备只归零上膛不发射；每次发射后有余镖则自动装下一发并锁止回位，等待下一次手势；最后一发打完正常空闲。保留左拨杆中→下全自动连发，比赛接管仍走原 `CommandSalvo(1)`。当轮主机测试 `1534740 checks PASS`（`-Wall -Wextra -Werror`），纯逻辑依赖检查无匹配；固件 `-j 1` 构建通过，`app_main.cpp.obj` 已重编，RAM `26.97%` / FLASH `23.31%`，当轮 ELF SHA-256 为 `23958f26d1c4e780b0a6690184e5f6345d77a87e0d4ab730020b587e963a7c75`。本会话无 5g 独立复审、烧录成功或实车通过记录。
- **操作手势（5g）**：右拨杆上、左拨杆中，拨轮正向推到底保持 2 s 后松开 → 未回零的轴按瞄准（pitch + yaw）→滑块顺序回零 → 上膛后停在 `latch=1 / step=空闲`；左拨杆每次中→上只发一发，拨回中等待自动换弹上膛完成，再中→上。切右拨杆中取消；切下在普通流程中暂停，取镖试运行/特定预取状态会取消，放镖释放窗口中断恢复仍按原规则报 `ReleaseInterrupted`。不能概括为所有无力路径都取消或都清除舵机目标。
- **库存与当前文件的差异（本次只读核查）**：本会话用户确认的 5g 目标是四发 `ResetFull()`（发射座、磁铁、右镖座、左镖座各一发）。但写交接时发现当前模块 HEAD 已为 `32a5016`（`Fix three-dart startup inventory`），`launcher_hw.cpp` 实际调用 `ResetSeatedHolders()`：发射座 + 左右镖座共三发，磁铁空；仍有 5d/标定/5f/5g 未提交改动。当时磁盘 `build/debug/DevC.elf` SHA-256 为 `f01b5f4ebddfbf214b84be7e02b3038e7f4a5f47e553b5fb74b0436bf868ffda`，已不同于上述当轮验证镜像；此次未重建、未确认该新镜像与源码对应关系。接手先核对这项后续变更来源及实际摆镖布局，不将旧四发说明直接套用于当前三发默认值。
- **工作副本边界**：本轮改动在 `dart-fw/Modules/local/DartLauncher`，未确认同步回 `xrobot-local/DartLauncher`。保留现有未提交改动；同步方案核对前不要运行 `xrobot setup --update local/DartLauncher`。构建统一 `cmake --build --preset debug -j 1`，影响模块尺寸时必须确认 `app_main.cpp.obj` 同步重编。

2026-12-02 ~ 12-05 现场状态确认与**任务 5e（皮筋稳定性/衰老后台自动采集、在线标定调参与 `Dart shot` 拉力快照）**规划定稿：
- **硬件与口径确认**：继电器 `IN` 线已修好；RS485 左站（`addr=2`）已通信正常，双站 `raw → N` 换算方向与系数（左零点 `-5`、右零点 `-4`、斜率 `2.06 N/raw`）已确认正确；确认固件中 `pitch` 丝杠轴即为调节皮筋松紧（预紧）的轴；DartStudio 3D 孪生 yaw 方向暂不修复，优先推进皮筋稳定性与衰竭监测。
- **任务 5e 定稿**（`plans/tasks/5e-rubber-stability-monitoring-final.md`，状态：已规划）：完成 A/B 双方案独立评审并合成定稿——固件新增 8 项在线调参（`ParamId 37..44`：左右零点/斜率、`kRubberRefF1/F2`、`kRubberMaxHoldSec`、`kRubberAgingWarnPct`，`host_port.cpp` 参数缓冲扩至 64）、`ShotRecord` 补齐三点拉力快照（蓄力前 $F_1$、锁止瞬间力、解锁前力 $F$ 及有效位掩码）与 `TelemetryEvent` 尾部兼容扩展（50→62 B）、串口 `Dart shot` 追加三点拉力打印；DartStudio 新增 `rubber_monitor.py` 后台自动落盘（`shots.jsonl`、`holds.jsonl` 含 3 帧防抖与离开锁止 10 s 恢复尾迹、`param_changes.jsonl`，每条关联调参快照，回放模式只读不写盘）与右侧「皮筋分析」标签页（松弛叠加曲线、循环衰减趋势表、阶段 B 中值建议力 $F_{\text{target}}=(F+F_2)/2$、「空载归零」快捷按钮与 UTF-8 BOM CSV 下载）。严禁将拉力接入发射/安全控制闭环，不修改 `twin.py`。待用户确认是否直接按 5e 定稿开工（或顺带将 `pitch` 位置微调接入上位机）。

2026-11-30 ~ 12-01 完成**任务 5d（DartStudio 上位机控制 6020 角度与舵机脉宽）**与**换弹机构重装标定**：
- **任务 5d**：沿用 `0xAA 0x55` 协议新增 `0x40 ActuatorCmd` / `0x41 ActuatorAck` / `0x42 ActuatorReleaseAll`，`TelemetryFast` 向后兼容扩展至 103 B（尾追加 `lock_pulse_us`、`crank_pulse_us`、`arm_target_rad`、`arm_raw`、`actuator_lease_mask`、`actuator_flags`，兼容旧 91 B 录包）；新增纯逻辑 `src/actuator_control.{hpp,cpp}` 实现全局准入（仅 `R=M` 手动 + 遥控在线 + 无故障空闲）、越界拒绝（`OutOfRange`，容忍 `float32` 边界 `1e-5 rad` 舍入误差）、锁止开锁硬门控（`LockOpenAllowed && !SliderMustHold`）与遥控器无条件抢占/3 s 心跳超时自动释放；`ServoRamp::AngleFromPulseUs` 与 `ServoPort::SetTargetPulseUs` 支持标定舵机平滑限速，推杆未标定模式走原始脉宽斜坡且严禁重配共用 TIM8；DartStudio 右侧新增「执行器控制」标签页（摆臂角度控制、推杆脉宽控制+标定抓拍便签、默认折叠的锁止控制+`confirmDlg` 二次确认、`Space` 键一键释放、WS 断开自动释放）。已完成第 2 轮复审全部 3 处收尾项清理，离线验证全绿。
- **换弹机构重装与标定**：重新开启 `kArmInstalled=true`、`kCrankInstalled=true`、`kCrankServoCalibrated=true`（`kReloadInstalled=true`）。摆臂 `kArmMax` 由 `50°` 放宽至 `52°`、`kFetchLeft=-37.92°`、`kFetchRight=46.7°`，自动装填放镖角统一改为 `+2.5°`（`launch_sequence.cpp`）；推杆舵盘重装后方向反转为 `kCrankServoDirection=-1`（脉宽变小 = 往下探，`kCrankRawPulseMin=500 µs` 防 `<500 µs` 解码失锁乱转），实测回填 `kCrankPulseRetracted=2500 µs`、`kCrankPulseFetchLeft=1522 µs`、`kCrankPulseFetchRight=1463 µs`、`kCrankPulseSeat=1575 µs`；装填滑块高度更新为 `kLoadPosition=-0.15760 m`（实测左 `-0.1583 m`、右 `-0.1569 m`）。继电器 `DC+` 误接 I2C 脚已改回 8 针口第 4 针 3.3 V，`IN` 信号线疑似断芯待更换复核。

2026-11-26 完成任务 5c（C 板直改 RS485 拉力变送器配置，经两轮审查 `APPROVED`）并完成实机排障验证：固件新增 Modbus `0x03`/`0x06` 与 `C4 3B A9 56` 改波特率帧（严禁且未实现改站号）、Host 协议 `0x30~0x33`、`TensionPort` 异步配置邮箱与自适应波特率探测/3 轮混速恢复，DartStudio 新增右侧「RS485配置」标签页。实机首次烧录曾因增量构建遗漏 `app_main.cpp.obj`（旧 5b 的 `sizeof(DartLauncher)` 少 56 B 导致构造越界踩坏 `.bss` 中 `Referee` 指针）引发开机 `HardFault` 与 USB 串口无响应；同时修复了 `TensionPort` 构造期重复 `SetConfig`、启动探测顺序改为先 9600 后 115200，并在 `LibXR` `stm32_uart.cpp` `SetRxDMA` 重启 DMA 前补清残留 `ORE/FE/NE/PE` 标志。重建烧录后 OpenOCD 确认零 Fault，USB `COM46` 秒连，`0x30→0x32` 实测读出总线 9600 bps、右站（`addr=1`）在线（`decimal_point=1, ad_speed=0, filter=2, zero_track=0, raw=-6`），左站（`addr=2`）当前离线待查接线/供电。

2026-11-25~26 完成任务 4k、5a、5b：4k 实现瞄准回零联动滑块回零；5a/5b 落地 DartStudio 上位机（`tools/dart_studio/`，HTTP `8760` + WS `8761`），支持 USB CDC 二进制遥测、运行时安全门控调参、四路示波器与嵌入式 MuJoCo 3D 数字孪生（单测 `10/10 OK`）。实车联调发现 `tools/dart_studio/twin.py` 中 `compute_yaw_slide` 符号与实车相反（实车 yaw 双端校准为先向右到底→向左到底→由左向右回中，MuJoCo 渲染左右相反），待将加号改为减号并更新 `test_twin.py`。

2026-11-24 完成任务 4j：启用 `kYawInstalled=true`（CAN2、C610 电调 ID 2、反馈 `0x202`），实现双端接触寻端→自动退离→算术中点回中与 4f 自动回零集成，实测 `span=43.375rev`，并将 `kYawCenterSpeed` 调为 `6000 rpm`、`kManualYawSpeed` 为 `4800 rpm`、`kYawPos.kp` 为 `0.06` 消除回中超调。

2026-11-24 完成任务 4i：临时关闭 `kArmInstalled=false` 与 `kCrankInstalled=false`（`kReloadInstalled=false`），解除换弹机构拆除后的离线阻断；保持 `kMagnetInstalled=true` 及历史标定值不变。

2026-11-24 完成任务 4g：新增 USART1 RS485 双站 Modbus RTU 轮询与 USB CDC 监控输出，USART1 设为 9600 并绑定 `tension_uart: usart1`。

| 对象 | 状态 |
|---|---|
| `dart-fw/` | 分支 `dart-launcher`，HEAD `e4f6f98`（`chore: checkpoint current board working tree`，含 4j/4k/5a/5b/5c 全部改动） |
| `dart-fw/Modules/local/DartLauncher` | 2026-12-24 深夜核查：分支 `snapshot/local-working-copy`，HEAD `f6bbb35`（`Fix tension aim latched continuous control`，父 `13dbd82`，13 文件 `+1039/−444`，任务 5r；前序 `13dbd82` 5q、`731573c` 5o、`c9d8eb7` 5n、`68fee8c` 5m 阶段 5、`51cc93e` 5m 初版、`c0efe56` 5d–5k），工作区干净；**5q/5r 已推 `li718peizhe/feibiao` main（5q `0930962`/`75baa9f`/`08c5170`，5r `b391830`），小电脑 `~/feibiao` 已同步至 `b391830`；未 push 模块 origin、未同步 `xrobot-local`**。基线仍为 `32a5016`。 |
| `dart-fw/Middlewares/Third_Party/LibXR` | 分支 `snapshot/local-working-copy`，HEAD `25ed6f7b`（`fix(stm32): clear stale UART errors before RX DMA restart`） |
| `tools/dart_studio/` | 上位机（2026-12-19 已把 5k 版全部 13 个文件推到 `li718peizhe/feibiao` main `02e0f68`，与本机逐文件 SHA256 一致；`tools/fake_vision.py` 在 `f33cc9e`），启动命令 `.\.venv\Scripts\python.exe -m tools.dart_studio.server`；含 5d「执行器控制」面板、103 B 遥测兼容与 5k 视觉 `TelemetryVision 0x12` / 顶栏 `VIS` 胶囊 / 视觉卡片 / 示波器「视觉 / Yaw」/ `bridge_agent --vision-pty`；`unittest` 18/18 通过，内联 JS `node --check` 通过 |
| 当前磁盘/板上固件（2026-12-24） | 磁盘 `build/debug/DevC.elf` SHA-256 `6ed7ea2a5b4e7aa62a8e716fa2849ceab7e1fcdf71bda9ad297452293ac23644`（9,947,776 B，提交 `f6bbb35` 的 **5r 镜像**；RAM 35752 B / FLASH 266068 B；`DevC.bin` 266,068 B，SHA-256 `6bcf30de229cba53b77f475b7d0d7e461b1a6fa99917c90a756170efe52a1885`）。**板上此前遥测出现 48..50（推测已烧 5q 或等效镜像），5r 尚未烧录**；5r 待烧录后验证上膛连续调节、单次武装与触限。历史：5q `298eb564…d765ce`（`13dbd82`，BIN 264716 B `c1cdd0de…7fd850`）、5o `2242eb49…c8331e`（`731573c`）、5n `f0934f80…87eb3`（c9d8eb7）、5m 阶段 5 `75f91797…`、5m 初版 `306dec1b…`/`0f2fa825…`、5k `98b86904…2141`、5j `82106ef6…f39522`、5i `ce6c51e1…6dfd787`、5g `23958f26…963a7c75`、5d `c711d8a5…5709504d`。 |
| 只读 SWD 追踪 | 历史绑定与验证见 `plans/tasks/3p-arm-trace.py` 及相应任务记录；当前磁盘 ELF 已更新，使用前必须按当前镜像重新核对绑定哈希和地址，不能沿用旧绑定 |
| 板上验证记录 | 用户确认参数版两侧自动取镖吸牢、无碰撞，两侧手动待命合适、稳定；4a 独立自动装填现场初步通过；4c 自动流程取镖偏高、未取到，手动拨轮触发取镖正常；4d 待现场验证。本轮未新增日志或分侧重复次数 |
| 其他备份 | `build/DevC-dbfea3a-before-3u.elf`（板上 3s，SHA-256 `C4BFBB04…B2985`）、`build/DevC-0323ca8-before-3s.elf`（3r，SHA-256 `25BA30E3…EEF25`）、`DevC-be9af19.elf`（3q2）、`DevC-2cc1764.elf`（3p 最终版）、`DevC-3l.elf`（11-11 磁铁台架版，不接 6020 时可用）、`DevC-3j.elf`；更早的见旧交接 |
| Referee 模块 | `dart-fw/Modules/QDU-Robomaster/Referee` 是独立克隆，带 3c 本地补丁（改了 `Referee.hpp`、`RefereeTypes.hpp`、`tests/types_test.cpp`），保留不清理。重新克隆会丢，丢了用 `git apply xrobot-local/DartLauncher/patches/QDU-Referee-3c.patch` 打回，不打 `referee_port.cpp` 编不过 |

回退基线（2026-11-26）：`dart-fw` 为 `e4f6f98`，DartLauncher 源仓与构建副本均为 `ced758f`。外层提交不会回退这个独立模块；`dart-fw/xrobot.lock` 仍锁定 `e17b490`，单按锁文件恢复会选旧模块。

**2026-11-26 代码审阅修复与验证**

| 已修复项 | 回归验证 |
|---|---|
| ② 同秒录包覆盖 | 固定时钟，连续开始、停止两次录包；生成两个不同文件，两段内容均完整保留。 |
| ④ 桥接误报已连接 | 本机回环测试依次验证连接中、对端不可达、握手成功、对端断开时的状态。 |
| ⑤ 网页写死 WebSocket 端口 | 网页使用服务实际绑定的端口；测试通过非默认端口连接正式服务并收到响应。 |
| ⑥ 仿真测试依赖个人 CAD 路径 | 现成模型测试缺少 XML 时直接报错，不再隐式重建；原始 CAD 检查移至 `simulation/test_cad_export.py`，通过 `DART_EXPORT_DIR` 显式指定资料。 |

本轮代码验证：DartStudio 13 项全部通过；仿真 21 项中 19 项通过，2 项原始 CAD 检查因未指定 `DART_EXPORT_DIR` 跳过。未连接实机。改动位于 `tools/dart_studio/` 和 `simulation/`，均不在 Git 仓内，未创建提交。审阅项 ① 的模块锁仍未同步（见上方回退基线）；③ 固件 CI 未改动。

| 机构 | 现状 |
|---|---|
| 滑块（2×M3508）和锁止（PM60S） | 车上稳定：回零、探测、找底上膛、锁止确认、空发、退膛都测过，底约 −317 mm |
| pitch（M3508 + 丝杠，皮筋预紧轴） | 车上可用，**即为调节皮筋松紧（预紧）的丝杠轴**：回零顶上端挡块、软限位 95 / −75 mm、松手就地保持；从低位回零没验证 |
| 摆臂（GM6020） | 2026-11-30 重装启用（`kArmInstalled=true`）：`kArmMax` 放宽至 `52°`（`kArmMin=-45°`），`kFetchLeft=-37.92°`、`kFetchRight=46.7°`，自动装填放镖角统一 `+2.5°`；已接入 DartStudio 5d 角度控制与实时 `raw` 回显；5j 起全部 `Action::Arm` 步骤超时统一为 6 s，故障/超时非阻塞蜂鸣器 + `fail_step` 日志，待实车验收 |
| 推杆（TD-8130MG） | 2026-11-30 重装舵盘后反向标定（`kCrankInstalled=true`、`kCrankServoCalibrated=true`、`kCrankServoDirection=-1`，脉宽变小 = 下探）：收起 `2500 µs`、左取镖 `1522 µs`、右取镖 `1463 µs`、装填放镖 `1575 µs`；原始下限 `500 µs`；2026-12-15 任务 5i 已将信号线换至 PWM 第 1 列 C1（`pwm_tim1_ch1`/PE9），与电磁铁共用 TIM1，待实车确认无抽搐 |
| 磁铁（CNMYE1-P25/29K + 继电器） | 断电吸持、通电放开（每次最长 3 s）；2026-12-02 确认继电器已修好可用 |
| 自动取镖试运行 | 2026-11-30 已更新左右取镖位（`-37.92°/1522 µs`、`+46.7°/1463 µs`），同一正向拨轮手势在持镖时转为独立装填 |
| 自动换弹 | 已启用（`kReloadInstalled=true`）：装填滑块 `-0.15760 m`、放镖角 `+2.5°`、推杆 `1575 µs`；5g 已接入手动逐发后自动换弹上膛。5j 起补齐四发半自动/全自动闭环：全部摆臂步骤 6 s 超时、不断电重置 4 发（自动档拨轮下 2 s）、3c `auto_cock→CommandLoad`、故障蜂鸣器与 `fail_step` 日志；已随 5k 镜像上板，待实车验收 |
| 独立自动装填（4a） | 用户反馈“现在自动装填大概没问题了”，现场初步通过。手动装弹组第一次正向拨轮 2 s 取一发，举着镖时再次触发则装填；左取镖后回 +2.0°、右取镖后回 +1.5°，2150 µs 下放后等待 0.6 s 再通电，随后收杆、找底锁止确认和回位，不发射、不预取。分侧重复成功率、落点与时序待专项记录 |
| 装填标定读数 | 15:57:18–21：左/右滑块 −197.52/−196.88 mm、`slider=-0.19720 m`、`crank=1830 µs/1.19059 rad`、raw 1949～1950、`home=1/1`、`latch=2`，无故障；释放及收杆由用户确认，该段未新增日志。15:14 左待命、15:15 右待命的连续日志均为收杆 1325 µs、无故障、转速 0、`stall=0` |
| 单发 | 10-22 带镖实打约 23 m（3i），之后没再打；推杆标定以后，发射不再被“推杆没有收起”拦下 |
| 3j 发射记录、3c 比赛流程 | 代码在现在的固件里，都没上车验证 |
| 拉力传感器（4g/5c 已上板） | 两台称重变送器站号为**左 2、右 1**，经 EKT010 接 USART1 PA9/PB7；2026-12-02 确认双站均已正常通信且 `raw → N` 换算方向与系数正确；待 5e 上板接入在线调参与后台松弛/衰减采集，并完成 80 Hz + 115200 迁移复核 |
| yaw（M2006）、视觉 | yaw 已接线启用并完成 4j 双端寻端回中实车验证（CAN2 0x202，`span=43.375rev`）；**视觉与小电脑已上车（5k 只读接入）**：C 板 USB CDC 单口滑窗解复用 `0xA5` 16 B 视觉帧 → `VisionTracker` → `TelemetryVision 0x12` → DartStudio `VIS` 胶囊/视觉卡片/示波器，200 ms 无帧判离线；协议修订 `plans/vision-protocol-v1.1.md`（always 模式 + 200 ms 离线 + 滑窗状态机 + v2.0 附录）；**5m 视觉 yaw 步进闭环瞄准已实现并台架验证（初版 `51cc93e`、阶段 5 默认值固化 `68fee8c`）**：停稳 100 ms 后等 `Clamp(t_offset+50,100,400)` ms 采 3 新帧平均，每步 ≤3° 视觉、最多 3 次，`RampTo` 限速，`direction==0 && |avg|≤0.15°` 判到位，离线/无目标/符号矛盾保持不故障；16 m 固定靶实测 `gain=+945.1`（对中后写 `+945` 左右两次收敛 ≤0.02°、到位、无故障），默认值已回写 `945`（最终镜像待烧录）；`orientation_yaw` 仍 -1.23° 未改、物理炮筒零偏与 25 m/实车验收待补 |

装配开关（`src/dart_params.hpp`）：`kSliderInstalled`、`kPitchInstalled`、`kYawInstalled`、`kArmInstalled`、`kCrankInstalled`、`kMagnetInstalled`、`kCrankServoCalibrated`、`kLockServoCalibrated`、`kCockEnabled`、`kAutoEnabled`、`kLoadCalibrated`、`kReloadInstalled` 全部为 `true`；`kMagnetRelayActiveHigh=false`。

机械历史确认：放镖留有间隙，通电释放后飞镖下落卡座，早期手动近 0° 验证断电留座、收杆不带起；独立自动装填当前为左取镖后 +2.0°、右取镖后 +1.5°，推杆 2150 µs，下放到位后等待 0.6 s 再通电。4a 烧录后用户反馈自动装填大概没问题；分侧落点、重复成功率及推杆到底与继电器先后待专项记录，左右取镖下探与 36.16° 待命角沿用。编译烧录证据见 `plans/tasks/4a-right-load-arm-one-half-degree.md`，完整装填恢复证据在 3z，2150 µs 修正证据在 3v，早期读数保留在 3r。

已知遗留：
- 摆臂手动操作（3q 的自动流程绕开了）：镖座松手保持电流常常正好卡在 1.2 A，堵转保护 2 s 后触发，之后往外推不上去，要往回拨一下摇杆、等 2 s 才解除；推不动时松手会把推的电流存进保持，之后摆臂可能自己往外走（11-12 23:43 追踪里走了 4.4°）。要改先问用户。
- 遥控器掉线时摆臂断电往下掉，用户 11-12 定不改。
- 3c：结算时如果已经停在“没锁住、滑块托着发射机构”的故障状态，没有自动退回安全状态的办法，要人脱困；适配层几道把关（`launch_allowed` 检查、第一拍 `StopMotors` 和 `StartHome` 的先后、自动复位）主机测不到；控制线程栈 4096 B 的余量没量。5j 已将 `CommandLoad()` 纳入 `Cocking()`，结算时不再中途取消装填，但已停在托持故障态仍需人工处理。
- 上着膛断电时夹爪会不会被皮筋顶开没测过，所以收车和断电前先退膛。
- 5j 待实车确认：`ArmAt()` 的 `1°/s` 速度判据与 `HoldPosition()` 回弹死锁是否会误判到位；`kMatchCockCutoff=40 s` 对第 3/4 发换弹耗时（估 25~35 s）余量；蜂鸣器 `ever_ready_` 台架静音门控是否符合现场习惯。若仍出现超时，以串口 `故障/失败步/d/l/a/tg/st/t` 与 `Dart fail_step` 继续定位。
- 5k 待台架/实车确认：真实视觉帧是否与 `plans/vision-protocol-v1.1.md` 示例一致（尤其 `t_offset` 是否小端；若 DartStudio 显示几万 ms 即视觉端写成大端）、视觉能否比赛时用 `always` 模式（无目标发 `state=0` 心跳）；小电脑 `/dev/ttyACM0` 的 `--vision-pty` 复接方式与真实视觉联调待现场验证；见 `plans/tasks/5k-vision-protocol-integration-final.md` 第 6 节。

## 4a 现场操作记录

4a 历史镜像 SHA-256 为 `AB42475473E7ECE233DD7B733F2322DB0B11EA5657EB8634C2D39106FD81EC5C`，本节为 4a 历史记录，当时 `build/debug/DevC.elf` 已更新为 4e；烧录命令与回零步骤仅作参考，当前镜像以顶部 5k 为准。烧录前状态为无力、`latch=2`、滑块约 +341 mm、推杆 1325 µs；烧录复位后串口为 `mode=0 fault=遥控器离线 home=0 latch=0`，需重新回零。再次烧录前确认未上膛；滑块托着未锁住发射机构时保持供电，按脱困流程回到顶部。PowerShell 命令：

```powershell
Set-Location 'C:\Users\Lenovo\Desktop\xrobot\dart-fw'
cmake --build --preset debug
& 'C:\Users\Lenovo\.eide\tools\openocd_7a1adfbec_mingw32\bin\openocd.exe' -f interface/cmsis-dap.cfg -f target/stm32f4x.cfg -c 'program C:/Users/Lenovo/Desktop/xrobot/dart-fw/build/debug/DevC.elf verify reset exit'
```

看到 `** Verified OK **` 后重新回零：右拨杆中，左拨杆上，拨轮向上保持 2 s 回 pitch；左拨杆中，拨轮向上保持 2 s 回滑块。左拨杆下切到装弹组，确认接镖座为空，拨轮向上保持 2 s 取第一发；取镖完成、磁铁吸住飞镖后，拨轮再次向上保持 2 s 开始完整自动装填。

完整装填顺序为：推杆收起、摆臂回放镖位（左取镖 +2.0°／右取镖 +1.5°）、找底、滑块抬至 −0.19720 m、推杆下放 2150 µs、等待 0.6 s、继电器通电、推杆收起、再次找底、锁止确认、滑块回位。完成应为 `latch=1`、滑块回位、推杆收起、发射计数不增加；流程期间不要动摇杆或拨杆。释放通电至收杆完成之间切无力会报 `ReleaseInterrupted`，保持滑块托持。

## 下一步

0. **2026-12-23 当前重点/已完成（最新）**：
   - **2026-12-24 任务 5r 拉力闭环修复已实施、审查 `APPROVED` 并推送同步（模块 `f6bbb35`，feibiao main `b391830`，小电脑已到 `b391830`），待烧录 5r BIN + 台架验收/采数**（见上文 5r 小节：上膛 `Latched` 门控、连续平滑 `TrackRamp`、单次武装防切组自启、48..50 白名单；审查报告 `plans/tasks/5r-tension-control-latched-continuous-review-r1.md`，无 P0/P1；板上此前出现 48..50 推测已烧 5q，5r 必须重烧验证；当前服务 8760/8761/8766 正常、Chrome 已刷新）。
   - **2026-12-24 任务 5q 拉力瞄准闭环已实施、审查通过并推送（`13dbd82`，`APPROVED`）；已推 feibiao main `0930962` + `75baa9f` + `08c5170`，小电脑 `~/feibiao` 已同步并保持本地 6 个修改文件 + 未跟踪 telemetry；页面同时含 BIAO 面板与「拉力」页，`/api/vision/status` 正常、`detected=false`；板上已见 48..50（41 项参数，推测已烧 5q 或等效镜像），待 5r 烧录与台架验证（此前 `fault=1 RemoteOffline`、`homed_mask=0x10` 待开遥控器回零）；采数记录输出 `records/20261224_5q_tension/telemetry.jsonl`。**
   - 已完成并关闭：任务 5o（自动模式发射前视觉 yaw 对中，item 36）——实现/测试/审查/烧录/16 m 靶心 2 轮/回退（gain=0、无目标）/小位移再捕获全部通过；皮筋拉力—落点距离第一轮（item 35）已汇总归档。
   - 剩余 5m/5o 验收：① 完整 ±280 mm 双向再捕获（当前 yaw 近正软限位 129.97 rad，右移 28 cm 可测；左移最多约 0.5°≈14 cm）；② 离线/坏帧不故障复测；③ 25 m 靶验收（考核门槛 25 m；比赛场地按图纸基地≈24.44 m、前哨站≈15.20 m，当前实测靶水平≈16.2 m/高≈1.4 m/37°、pitch≈89.6 mm、左/右端观测力≈167/163 N）；④ 可选 5p：固件固化默认容差 0.05° 与 Hold 再捕获阈值 0.30°→0.10°（需再烧录；当前 0.05° 仅 RAM）；⑤ 第二发放置位置略偏右观察（当前 kLoadAngle=+2.2°）；⑥ `orientation_yaw=-0.030875` 仅存在小电脑 `BIAO/config/camera_calibration.yaml`（BIAO 未纳入 feibiao 仓库），需备份/同步。
0. **（历史记录，2026-12-20）5n 已烧录，复测四发连发；5m/5k/5j 验收其后**（其中真实 BIAO 联调、orientation_yaw、5o 已完成，见顶部 2026-12-23 记录）：
   - 2026-12-20 深夜已用 100 kHz OpenOCD 把 5n 镜像（提交 `c9d8eb7`，`DevC.bin`/ELF SHA-256 `f0934f80…87eb3`，含 5m 默认 `VisionYawGain=945`、`kLoadPosition=-0.15820 m`、`kLoadAngle=+2.2°`）写入并 verify 通过。复测重点：四发连发第 2 发放置不再掉镖、第 3 发摆臂不再偏右、飞镖嵌入滑槽；若仍偏高/偏右按 0.3~0.5 mm / 0.1° 步进再调 `kLoadPosition`/`kLoadAngle`。烧录/复位会松力：退膛、不带镖、机构解除储能、滑块未托持未锁住机构、手离开机构、前方无人；默认视觉增益 945，自动/手动瞄准组有目标会动 yaw。
   - 5m 剩余验证（视觉组为主，用户只动遥控器）：① ±280 mm 再捕获（可经 PTY 注入 `state=1 yaw=+0.64° dir=1` 或 `-0.64° dir=2` 持续 1~2 s 模拟，固件 `0.30°` 再捕获阈值应重新采样修正后到位；或物理移靶）；② 坏 CRC 直测（可选，5k 台架已覆盖 149 坏帧丢弃、无故障）；③ 物理炮筒零偏/绿线核对（`orientation_yaw` 当前 -1.23° 未改；对中后收敛正常，但建议沿炮筒/激光核一次或 16 m 实打一发）；④ 25 m 靶亮度/HSV/曝光与实车固定靶验收；未实车验收前不用于发射。
   - 5m 实车（后续）：真实 BIAO `always` 模式 + `bridge_agent --vision-pty` 对固定目标验证收敛、方向、`direction==0 && |avg|≤0.15°` 到位与 ±280 mm 目标再捕获、离线/坏帧/符号矛盾不故障；记录 `Dart vis`、`yaw_target/yaw_pos`、`视觉瞄准:` 日志。
   - 5k/5j 验收：若已烧 5m 镜像，5k `Dart vis`/`VIS` 台架与 5j 四发实车验收仍照下面执行（5m 含 5k/5j 全部改动）；日志无 `Dart vis` 行才需烧 5k 镜像（`98b86904280d6b7d5553cf6aab3848bfdf8f29335a2562512bb8d1b407692141`）。
   - 5k 台架验证：小电脑上运行 DartStudio（`tools/dart_studio`，可从 feibiao main 取）与视觉程序；视觉 `config/system_config.yaml` 的 `send_mode` 切 `always`、`device_name` 指向复接 PTY；用 `python tools/dart_studio/bridge_agent.py --port /dev/ttyACM0 --vision-pty /tmp/ttyDartVision` 启动单口复接，DartStudio 连 `ws://127.0.0.1:8766`（若 DartStudio 直接串口连 C 板则不需要 bridge）。先用 `python dart-fw/Modules/local/DartLauncher/tools/fake_vision.py --port /tmp/ttyDartVision --wave sweep`（直连串口则用 COMx）发假视觉帧，看 DartStudio 顶栏 `VIS` 胶囊、实时遥测「视觉输入 (0xA5)」卡片、示波器「视觉 / Yaw」预设；按 `p` 停发约 200 ms 应变 `VIS 离线`；按 `e` 注入坏 CRC 后 `crc_err` 递增并自恢复；全程不应有电机动作、蜂鸣器或 `SafetyFault`。
   - 5k 真实视觉联调：核对 DartStudio 的 `yaw / direction / t_offset / rx_ok / rx_crc_errors` 与视觉 `[TX]` 日志一致、`dir_sign_mismatch=0`；`t_offset` 若显示几万 ms 说明视觉端写反字节序，反馈视觉组。
   - 5j 实车验收：先确认推杆信号线已按 5i 接到 C1（`pwm_tim1_ch1`/PE9），并按四发位摆好实体镖：发射座、磁铁、右镖座、左镖座各一发，确保推断库存与实体一致。自动档 `R=U/L=M` 拨轮向上 2 s 准备；连续 4 次 `L: 中→上` 发射，重点看第 3/4 发不再 `步骤超时`；人为制造一次故障，确认蜂鸣器响且串口有 `故障/失败步/d/l/a/tg/st/t` 与 `Dart fail_step=`；4 发打空后补摆实体镖，自动档拨轮向下 2 s 应打印 `库存已重置为4发满装`；再试一次 `L: 中→下` 全自动 4 发；仍超时则记录 `失败步`、`tg`、`t` 日志再定位，并实测 `kMatchCockCutoff=40 s` 余量。
1. **任务 5l 皮筋衰减监测与科研数据档案（已规划，待用户指示是否派 worker）**：
   - 定稿 [5l-rubber-decay-monitoring-final.md](plans/tasks/5l-rubber-decay-monitoring-final.md) 取代 5e 未实施部分，5e 不再单独实施；数据口径以「套 = 独立试样单元、双端配对、非等间隔纵向观测、半年周期、总循环 ≤1000」为准，结论只到宏观力学统计特征、测量不确定性与时间相关性。
   - 实施时派 worker 在 `dart-fw/Modules/local/DartLauncher` 现有工作副本上增量做（词表：0x13 张力质量 46 B、`TelemetryEvent` 50→68 B 双端分通道、`Dart shotF` 另起短行、DartStudio `rubber_archive.py` 与「皮筋档案」页）。
   - 注意：Windows 下 Ninja 并发偶发 `libxr.a` / `.obj` 截断，构建务必用 `cmake --build --preset debug -j 1`；因会改变 `sizeof(DartLauncher)`，必须确认 `app_main.cpp.obj` 同步重编。
   - 烧录后结合 DartStudio「在线调参」「RS485配置」（双站切 `80 Hz + 滤波 1 + 115200`）与「皮筋档案」页实测保压松弛曲线、循环衰减、数据质量表与 `Dart shotF` 双端三点力快照。
2. **工作副本同步**：5d–5k 本地 checkpoint `c0efe56`，5m 提交 `51cc93e` + 阶段 5 提交 `68fee8c`（`snapshot/local-working-copy`，工作区干净）；5d–5k 源码已推到 `li718peizhe/feibiao` main `c6f1689`，**5m/5n/5o 已推 `li718peizhe/feibiao` main；未 push 模块 origin、未同步回 `xrobot-local/DartLauncher`**，后两者待用户授权后再做（`artisans_dart.yaml` 的 5i 改动仍未提交在 `dart-fw` 外层）；5l 仅在实施后纳入。
3. **DartStudio 3D 孪生 yaw 方向修正（暂缓）**：用户确认暂不优先；后续将 `tools/dart_studio/twin.py` 中 `compute_yaw_slide` 的 `+` 改为 `-` 并更新 `test_twin.py`。
4. **皮筋中值发射力闭环与控制逻辑（后续单独立项）**：在 5l 采集充分的松弛与衰减数据、确认安全边界后，再单独规划结合 `pitch` 预紧轴的拉力闭环控制逻辑；当前 4g/5c/5l 均不接入发射或安全状态机。
5. **现场完整流程演练（比赛流程 3c）**：有场地时用假裁判跑单发和连发考核演练。
6. 长期顺序按 `plans/rules-2027-dart.md` 第五节：皮筋标定与衰减摸底（5e） → 射程/预紧控制（pitch） → yaw → 预置位 → 换弹装车 → 考核演练 → 3c 上车 → 视觉 → 检录 → 制导镖。

完整形态考核要点（细则在第七节）：
- 必做两项各 10 分：散布（16 m 或 25 m，试打 1 发当靶心，再连发 8 发）；固定目标（考核门槛：前哨站 16 m 以外、基地 25 m 以外的小装甲模块，8 发算命中率；25 m 外左右偏约 0.15° 就打不中，要 yaw 微调）。**注意**：2026-12-23 按用户提供的场地图纸（`rules/field_2027_dart_targets.png`）核算，比赛场地发射站到前哨站 ≈**15.20 m**、到基地 ≈**24.44 m**（比考核门槛各小约 0.8/0.6 m）；16/25 m 是考核摆靶最小距离，不是比赛场地实测距离。
- 选做：25 m 外随机固定、随机移动、末端移动，各连发 8 发；后两种只能靠制导镖。
- 发射时目标附近有人：该项 0 分，总分再扣 20 分。
- 发射架最多装 4 发，连发 8 发中间至少手放一次；如果限时或不许中途手放，换弹要在考核前做完。
- 射程：发射力不变时，俯仰 25~45° 只能调到最大射程的约 77%~100%，16 m 和 25 m 多半顾不全，要机械能调发射力。

候选的固件小任务（每条单独编号，先和用户定范围）：俯仰按角度显示、软限位卡在 25~45°（要先标定 `pi` 和角度）；瞄准组拨一下动一小步；发射前蜂鸣器提醒；一键收车（pitch 自己开到 95 mm）；回位到位范围 3 mm 收到 1 mm（问过，没回）；脱困成功的提示；pitch 低速 PID；摆臂镖座保持电流卡在堵转限值的问题（见“已知遗留”）。

## 工作方式

- **2026-12-14 起由 Orca 编排协作**：主对话负责需求、A/B 方案与定稿、派发和文档；代码实施交 worker，独立审查交 reviewer（worker ↔ reviewer 自治闭环）。worker 需完成主机单测、纯逻辑依赖检查和固件构建，reviewer `APPROVED` 后才算完成；主对话不直接改实现代码、不烧录、不 push、不开 PR。
- **2026-11-21 ~ 12-13 由 Gemini CLI 直接完成（历史）**：方案设计、任务文件编写、代码修改、主机回归、模块同步、固件编译与交接更新均由 Gemini 直接完成，不再默认委派 Codex 执行；仅在用户明确要求时才使用子代理或外部代理。
- 全程简体中文（原 `honey` 开头为 `.codex/AGENTS.md` 历史约定，Gemini 会话不再沿用）。
- **少问、做完**（11-11 用户要求）：先查代码、配置和记录。用户只做软件，给不出硬件参数（允许通电时间、触发档位、保护器件之类），就取安全默认值写成命名参数，汇报里写台架要验证什么。不发问卷，不把步骤挂在“等资料”上。只有没有安全默认值、答案又会改变实现时才问，一次一个短问题。
- **不写防御性代码**（11-13 用户要求，细则见“代码规范”）。
- 任务文件：一个任务一个 `plans/tasks/<编号>-<短名>.md`，按现有编号顺延；最新为 **5m**（已实施、台架标定/收敛/安全验证通过、阶段 5 默认值固化并过审，最终镜像待烧录、未实车）。写清背景、为什么改、要改的地方、允许改的文件、验证命令、停止条件和现场验收项；不整份读 `plans/dart-fw-libxr.md`，默认不运行 graphify，不写“不猜测”“逐次确认”“等资料后实施”。
- 烧录由用户在自己终端做：用户说“烧录”或“给我烧录命令”就给出与当前 ELF 匹配的命令，附一句提醒：烧录会复位、电机会松开，手离开摆臂和夹爪，上着膛先退膛，滑块托着没锁住的发射机构时不能断电或烧录。
- 给现场的步骤一次一个阶段，写清动作、预期结果和要发回什么。用户负责遥控器和观察；接线、焊接、万用表交给队里硬件同学。
- Git：两个仓库各在当前分支上提交，不新建分支、不 push，不 reset / restore / clean / amend，不跳过 hooks；`git add` 和 `git commit` 分开运行，提交后用 `git rev-parse HEAD`、`git branch --show-current`、`git status --porcelain` 核对（沙箱有时会吞掉 git 写入）。`xrobot/` 根目录没有 git，`handoff.md` 和 `plans/` 直接保存。
- 安装软件、依赖、缓存先确认放 D 盘；必须放 C 盘先问。需要用户登录或交互确认时给 `! command`。只有用户要求才用子代理、运行 graphify。
- 串口：C 板 USB CDC 是 COM46（VID 1D50、PID 6199），调试器串口是 COM41，每次重新识别。用户常直接贴串口日志或贴 DeepSeek 的汇总；用户的串口工具每段前加 `[hh:mm:ss] <<`，一行常被拆成几段，`Dart` 常被拆成 `D` 和 `art`，开头几行是旧缓存。
- 摆臂 50 Hz 只读 SWD 追踪：`plans/tasks/3p-arm-trace.py`（用户在自己终端跑，`.venv` 里 `python plans\tasks\3p-arm-trace.py --duration 90`，输出 `plans/tasks/diagnostics/arm3p-*.csv`），分析用 `plans/tasks/3p-arm-trace-summary.py`。脚本绑定 ELF 哈希和内存地址，11-14 已更新为 `dbfea3a`（3s，SHA-256 `C4BFBB04…B2985`），语法、帮助入口和 26 项 ELF 地址/字段核对通过，现场采样待运行；换了固件要先用 `C:\Users\Lenovo\.eide\tools\gcc_arm\bin\arm-none-eabi-gdb` 从新 ELF 重新取地址。用户追踪时不要另开 OpenOCD（同一个 CMSIS-DAP 两个进程会报 command mismatch）。
- 维护这份交接：每次只更新“当前状态”“下一步”和提交记录，每个任务几行；调试经过和证据写在任务文件里。汇报和交接只写做了什么、看到了什么、还要现场验证什么，不写“不能据此确认”之类的免责句。

## 代码规范

- 一个功能一对 `.hpp/.cpp`，头文件 `#pragma once`，文件名小写加下划线；改已有功能沿用对应文件。
- `src/` 是纯逻辑，不包含 LibXR、HAL、FreeRTOS 头文件，用 C++17 在主机上测；`src/hw/` 是 LibXR 适配层，主机不编译，只靠固件编译（BSP 的 C++20）检查。
- 最小范围修改，复用现有接口；不加推测性功能、依赖、兼容层或 TODO。常量用 `constexpr`，选项用 `enum class`，不新增宏；一行一条语句，写法和周围一致。中文注释只写意图、约束和不明显的机制（尤其方向和单位换算）。
- 控制循环里不 `new`、不 `malloc`，用固定容量存储；`src/` 不用 `std::vector`、`std::function`、异常、RTTI（测试代码可以用 `std::vector`）。
- 单位 m、rad、s、N、A。电流原始值：C620 ±16384 对应 ±20 A，C610 ±10000 对应 ±10 A，GM6020 ±16384 对应 ±3 A。
- **不写防御性代码**（11-13 用户要求）：
  - 只在外部输入进来的地方检查：遥控器 DBUS、裁判系统、CAN 电机反馈、串口。调用方已经保证的前提（`constexpr` 参数、同一模块传来的值、入口已经检查过的状态）不再检查。
  - 不为不会发生的情况加分支、回退、夹紧、`isfinite`、默认值或日志；同一个判断不在几层重复；改行为就直接改，不加开关保留旧行为。
  - “关键安全规则”里列的判断是需求，照写照留；规则以外不自己加安全关卡。
  - 测试只测需求里的行为和安全规则，不给内部函数补无效输入测试。
  - 已有的检查不顺手删（删是另一个任务），只是本次改动不新增。
- 日志：`XR_LOG_INFO` / `XR_LOG_WARN` 一条最多 64 字节（一个汉字 3 字节）；`LibXR::STDIO::Printf` 的 `%s` 参数不能是空串（LibXR 遇到长度 0 的片段会丢掉这次打印的后半截）。
- 方向反了改 RMMotor 实例的 `reverse`，不改 `MotorAxis` 的正负号；两台滑块一起改。

## 工作流程和命令

1. 预检：两个仓库的分支、状态、HEAD 和本文对照，保留已有改动。
2. 主机测试（改了 `src/` 就跑；核对新增、改动的检查，不只看 PASS 数）：
   ```powershell
   $env:PATH = "C:\Users\Lenovo\AppData\Local\Programs\Webots\msys64\mingw64\bin;" + $env:PATH
   Set-Location C:\Users\Lenovo\Desktop\xrobot\xrobot-local\DartLauncher
   $src = (Get-ChildItem src\*.cpp).FullName
   g++ -std=c++17 -Wall -Wextra -Werror -O1 -Isrc test\host_test.cpp $src -o build-host\host_test.exe
   .\build-host\host_test.exe
   Select-String -Path src\*.hpp, src\*.cpp -Pattern '#include\s*[<"](libxr|stm32|cmsis|FreeRTOS|main\.h)|#define'
   ```
   最后一条是纯逻辑依赖检查，应该没有输出。
3. 在 DartLauncher 当前分支（目前 `codex/apply-load-position-calibration`，提交前确认修改文件为 LF 行尾）上提交，然后同步模块、编译固件：
   ```powershell
   Set-Location C:\Users\Lenovo\Desktop\xrobot\dart-fw
   Copy-Item build\debug\DevC.elf build\DevC-<板上那版的模块提交>.elf
   xrobot setup --update local/DartLauncher
   git -C Modules\local\DartLauncher log --oneline -1
   cmake --build --preset debug
   Get-FileHash build\debug\DevC.elf -Algorithm SHA256
   ```
   - 副本的提交必须是刚才那个；不对就停，不进副本 fetch 或 checkout，不手改 `xrobot.lock`。
   - xrobot 提示安装 1.0.0、固定 1.0.1 是已知的，退出码 0 就继续，不升级。`xrobot setup` 偶尔报 502，原样重跑一次。
   - 改了 YAML 或模块构造参数才需要 `xrobot gen -c User/RobotConfig/artisans_dart.yaml`。
   - 已知的老警告：referee.h 的 packed、CMake 的 `enable_language`、Eigen 的 `CMP0146`；模块文件不能有新警告。CCMRAM 64 KB / 64 KB 是 FreeRTOS 堆，正常。
   - 编好以后在 dart-fw 的 `dart-launcher` 上只提交 `xrobot.lock`。
4. 烧录（用户在自己终端运行）：
   ```powershell
   & "C:\Users\Lenovo\.eide\tools\openocd_7a1adfbec_mingw32\bin\openocd.exe" -f interface/cmsis-dap.cfg -f target/stm32f4x.cfg -c "program C:/Users/Lenovo/Desktop/xrobot/dart-fw/build/debug/DevC.elf verify reset exit"
   ```
   看到 `** Verified OK **` 才算烧好。主机测试、编译、烧录、实车验收分开记，不能互相替代。
   - **2026-12-20 晚经验 -> 2026-12-21 定位**：默认 2000 kHz 若出现 `clearing lockup after double fault` / `Failed to enable the FPB` / `Failed to read/write memory at 0x2000xxxx` / `timed out while waiting for target halted` / `external reset detected`，多因 SWD 高速写不稳或 flash 内容损坏导致双异常 lockup。`program ... verify reset exit` 内部会执行 `reset init`，而 `target/stm32f4x.cfg` 的 `reset-init` 事件会把 `adapter speed` 提到 **8000 kHz**（PLL 切 64 MHz），线材/探针余量不足时就会随机失败，写坏 flash 后芯片进 HardFault lockup。
   - **2026-12-21 关键修正（"需要断电再上电才能烧录一次"）**：不能只用 `init; halt` 跳过复位——固件正常运行时直接 `halt` 后写 flash，OpenOCD 的 stm32x Flash 算法会 `timeout waiting for algorithm, a target reset is recommended`（停在 FreeRTOS `prvIdleTask` 那次实测；`flash write failed = 0x00000040` 是 r0 残留的 FIFO 基址 `0x20000040 & 0xF2`，不是 PGPERR）。且 `flash write_image erase` 在报错前已经擦除 flash（`auto erase enabled`），芯片变空 flash 后只能断电/复位回到干净状态，于是表现为“每次上电只能烧一次”。稳定序列必须先 **reset** 再低速写 BIN：
     ```powershell
     & "C:\Users\Lenovo\.eide\tools\openocd_7a1adfbec_mingw32\bin\openocd.exe" -f interface/cmsis-dap.cfg -f target/stm32f4x.cfg -c "adapter speed 1000" -c "init" -c "reset halt" -c "adapter speed 1000" -c "flash write_image erase C:/Users/Lenovo/Desktop/xrobot/dart-fw/build/debug/DevC.bin 0x08000000" -c "verify_image C:/Users/Lenovo/Desktop/xrobot/dart-fw/build/debug/DevC.bin 0x08000000" -c "reset run" -c "shutdown"
     ```
     `reset halt` 只会触发 `reset-start`（把速度设回 2000 kHz，随后 `adapter speed` 再设回目标速度），**不触发** `reset-init` 的 8000 kHz，也不会把 PLL 切到 64 MHz。2026-12-21 用户嫌 100 kHz 太慢，改用 **1000 kHz**；若仍出现超时/verify 失败再退回 500 或 100 kHz。更坏时先 `-c "init" -c "reset halt" -c "stm32f4x mass_erase 0" -c "shutdown"` 再跑上面；看到 `verified 258284 bytes` 等效成功。固件本身无 SWD/低功耗/看门狗相关代码，PA13/PA14 为 Serial_Wire。

## 关键安全规则（写代码和审代码都按这些查）

- 皮筋一直把发射机构往上拉。滑块已回零、锁止状态不是“已锁住”、滑块低于停靠位 10 mm 以上（`SliderMustHold`，门槛 356 mm）三条同时成立时，滑块正托着没锁住的发射机构。这时不管什么原因停机（故障、取消、无力、遥控器离线），滑块都必须原地保持，只清其他电机；否则等于走火。回零以后的 pitch 停机时也按当前位置保持。
- 锁止状态三种：未知（开机时、发出合上指令以后）；已锁住（只有锁止确认或探测通过才记）；已放开（发出开锁指令那一刻就记）。
- 开锁只有两种：正式发射只在“发射：解锁”这一步，并且要过 `FireBlocker()`（其中滑块不低于 361 mm）；其他时候要 `LockOpenAllowed()` 为真，也就是已放开，或者这次慢压找到了底、滑块正压在底上（`at_bottom`）。适配层 `State()` 里 `at_bottom` 永远是假，所以手动只有“已放开”时才能开夹爪。
- 找底：0.05 m/s 往 `kPressSearchLimit`（名义硬底下面 40 mm）慢压；电流不小于上限 95%、0.2 s 内移动不超过 0.5 mm 算压不动。压不动以前要推着发射机构走够 2 mm，否则报“下压被挡住”；压到最低也没碰到底报“压到最低也没碰到底”。手动往下只到探测位。
- 状态未知时先探测：滑块慢慢走到锁止位上方 30 mm，停稳后只看 0.2 s 的保持电流，一直高是已放开，一直低是已锁住，有高有低报 `ProbeFailed`；移动途中的电流不算。
- 锁止步骤至少等 `kLockSettleTime` 0.6 s，推杆步骤至少等 `kCrankSettleTime` 0.6 s：斜坡比舵机快，两个舵机都没有位置反馈。
- PM60S 一顶住限位就卡死（一直出力、发热、不响应，断电才恢复）：标定后夹在 1500~2000 µs；绝不能用 C 板排针的 5 V（只有 4.92 V，低于下限）。
- 磁铁断电有磁性，断电不等于放开。每次通电最多 `kMagnetOnLimit` 3 s，无力或故障立即断电吸持。自动换弹里放镖通电以后、推杆收起以前无力过，恢复时报 `ReleaseInterrupted`，不接着收推杆。
- 取镖试运行（3q4）：推杆下探到镖上以后就当磁铁上有镖，操作手拨轮往下放镖以前不许再取（不然会吸着镖去撞另一侧的镖）；无力时直接取消，不暂停后接着做（摆臂断力会掉）。
- 没装的电机每拍照常喂 `Safety` 反馈时间、照常发零电流：RMMotor 同一组控制帧少发一个，整帧都发不出去。装了的电机一离线就 `fault=电机离线`，整车停。
- 遥控器 DBUS 按线路空闲 3 ms 分帧（`DbusFramer`）；QDU 的 DR16 模块每次固定读 18 字节会错位，不用它。
- 离开手动模式（`leave_manual`）要停掉手动点动；回零途中切模式会打断回零。
- pitch 回零和没回零的点动最多 869（1000 N），不能再加，否则联轴器打滑。
- 发射方向前面、靶附近不能有人；有人去量落点或捡镖以前，先切无力，确认没上膛。
- 比赛流程（3c，细节在 README“比赛流程”）：
  - 接着裁判系统时，只有“未开始”“比赛中”允许上膛和发射（R50）：`FireBlocker()` 阶段不对返回 `OutOfMatch`，适配层上膛和发射入口各查一次 `launch_allowed`，`LaunchSequence` 自己也拒绝。
  - 比赛中和结算中不检查遥控器（`remote_required` 为假）；裁判系统离线照样 `RefereeOffline` 停机，该托住的滑块照样托住。
  - 0x020A 发射站状态 0 是“已开启”，模块里没收到过时内容全是 0：靠收帧序号判断，没收到过或超过 2 s 没更新都不算闸门全开；0x0001 超过 5 s 没更新按阶段未知，未知不许上膛和发射。
  - 急停只认开赛以后右拨杆这一拍拨到下，一直有效到下一场开始，只由故障复位手势解除；比赛中摇杆、拨轮、拨杆一律不理。
  - 结算时正在跑的上膛不取消，做完再退膛；发射、连发取消。
  - 自动复位只在遥控器不在线、电机和裁判系统在线、故障在 `MatchFlow::Recoverable()` 里时做，一场最多 2 次。
  - 开赛时没回零的轴自动回零（`kMatchAutoHome`）；pitch 起点太低会误判零点，准备阶段先用遥控器回好。

## 机构和实车数据

### 滑块和锁止
- 两台 M3508：CAN1，右 0x201（`reverse=true`）、左 0x202；原装 19:1，S3M 40 齿带轮（节圆 38.197 mm），左右镜像；同步带每根额定 220 N，电流上限 10326（皮带额定的 90%）。
- 坐标向上为正。回零顶 35 mm 防撞块记 0.370，停靠位 `kSliderPark` 0.366（实际停在约 363.5 mm）；探测位 −264 mm，手动下限等于探测位。底 10-20 以后一直约 −317 mm（锁止 −315.5）。挪了防撞块要上车看一次找到的底和停靠位。
- 发射机构从顶部放松到卡进夹爪要走 554 mm；皮筋拉满时滑块要约 350~390 N 才压得动；探测位附近电流 7500~9500，慢压到底贴着上限。
- 锁止舵机众灵 PM60S：60 kg·cm、270°，信号 TIM8 CH2（PI6，PWM 排针第 6 列），单独降压供电、地和 C 板相连；锁死 1500 µs、放开 2000 µs，舵盘重装过，原始行程 1469~2166 µs，再重装要重新量。
- 耗时：从“未知”上膛 17~20 s；锁住以后空发再上膛 5~6 s；退膛约 17 s。

### pitch
- M3508：CAN1，电调 ID 3（反馈 0x203），和滑块共用 0x200 控制帧。丝杠 BPGF-C7-12-2，导程 2 mm，额定 6000 N，行程 180 mm；断电不往下溜。
- 坐标：上端挡块 100 mm，软限位 95 / −75 mm，回零后停在 95。电流：回零以后上限 1738（约 2000 N）；回零和没回零的点动 869（1000 N，顶上端不能超过它）。
- 回零：左拨杆上、拨轮往上 2 s；5 mm/s 往上，满 869 且几乎不转 1 s 算到头，退到 95；走过 190 mm 还没堵转报“回零走完全程也没碰到头”（联轴器打滑或没碰到挡块）。起点要在上端 1~2 cm 以内（从低位回零没验证），所以收车前把 pitch 开到 95。没回零只能往上点动。
- 回零以后点动最快 10 mm/s，松手按位置保持并算到位（3i）；停机也保持。上电回零以后不要用手推它，重新使能时会开回保持的位置。转子 rpm ÷ 576 ≈ mm/s。摇杆推得小时 `cmd` 来回跳（速度环 P=15 太敏感），以后调。
- 给机械的建议（没回）：联轴器换带键或夹紧式；减摩擦、对正、配重平衡发射架。

### 摆臂（GM6020）
- CAN2，ID 1（反馈 0x205），电流环已用 RoboMaster Assistant 打开；QDU RMMotor 只发电流帧 0x1FE，±16384 对应 ±3 A，0.741 N·m/A，额定 1.2 N·m，持续堵转 0.86 N·m（约 0.90 A）。
- 单圈绝对编码器，零点 raw 1942（装填位 0 rad），往右 raw 变大、右为正。软限位 −45° / +50°，碰撞点约 −49.3° / +54.5°。镖座：左 −41.65°（约 −40.3° 起往回顶，要压进去），右 46.38°（3q4；手动吸上时是 46.88°，自动时看着高约 0.5°）。
- 11-12 22:34 追踪拟合：重力约 0.95 N·m（按 sin 角度），动 / 静摩擦约 0.35 / 0.45 N·m，惯量约 0.013 kg·m²；摆臂或联轴器有弹性，松手电流一降会弹回约 0.5°。
- 控制（3p）：摇杆推着位置目标走（`jog_moves_target`），目标最多领先 2°，点动、松手、到软限位都不清速度环积分；重力前馈约 0.8 N·m × sin，推摇杆时顺着方向的摩擦前馈约 0.3 N·m；只在顺着积分方向超速时泄积分；几乎不动时松手电流保持连续（最多 1.2 A），反向点动时扣回；摆臂摇杆死区 0.15、死区外 1.5 次方。电流上限 2.0 A，速度环 150/0.5；堵转保护在电流超过限值、不超过 2 rpm 持续 2 s 时限流，限值凉时 1.2 A，50 °C 到 65 °C 线性降到 0.85 A。
- 流程移动 `MoveTo`（3q~3q3）：像推摇杆一样走，巡航 60°/s，离终点越近越慢（最低 4°/s），到位 0.3°；终点前 1° 以内 0.3 s 挪动不到 0.1° 算卡住，先按 20°/s 加大推力推 1 s，还不动就地保持；每段移动开始时堵转保护重新计时。
- 加了配重或弹簧以后，重力前馈 `kArmGravityCurrent` 要改小。

### 推杆（TD-8130MG）
- PWM 排针第 7 列（C7 信号、B7 5 V、A7 地，`pwm_tim8_ch3`，PI7），和锁止共用 TIM8（上电 50 Hz）。30 kg·cm、270°、500~2500 µs。没有位置反馈。
- 标定（3q）：机构角 0 是收起 1325 µs，脉宽变大往下探（方向 +1）；左镖位 2288 µs、右镖位 2395 µs（11-13 用户手动压到能吸住）。上电自动收到 1325 µs。手动满杆 200 µs/s、最深 2500 µs；吸住镖以后按 `kCrankLiftSpeed` 抬起（约 990 µs/s，平常的斜坡约 2970 µs/s）。

### 磁铁
- CNMYE1-P25/29K：DC 24 V、3.2 W，断电吸持、通电放开，只许短时通电。24 V 从电池或分电板取（C 板没有 24 V 输出）。
- 继电器 SRD-03VDC-SL-C：跳线 L（低电平触发），DC+ 接 C 板 8 针口第 4 针（3.3 V，两排交错编号，第 4 针紧挨第 2 针 GND），DC− 接 PWM A3，IN 接 PWM C3（`pwm_tim1_ch3`，PE13），COM 接 NO。PE13 有上拉，固件接管以前是高电平，用 H 档会在上电和烧录时吸合，所以 `kMagnetRelayActiveHigh=false`。

### 拉力变送器协议要点（2026-11-22 解析"24V（485）绿色板 MODBUS 协议 9-30V 供电"说明书）

- **当前已实测状态（2026-11-22）**：两台变送器站号已通过 `ektx010-set-address.py` 改好，**左 = 站号 2、右 = 站号 1**（另一块 EKT010 留作备用/电脑调参）。实测复核参数（COM12，9600-8-N-1）：`01` 小数点=1、`06` 滤波=2、`07` 转换速度=0（10 Hz）、`08` 零点跟踪=0（已关）、`09` 站号=1/2、`10` 波特率码=1（9600）、`11` 显示类型=0（`02` 为符号、`03` 为无符号显示值）。
- 供电 DC 9–30 V（接 24 V）；485+ = A、485− = B（各家丝印 A/B 常对调，第一次上电全无应答就先对调 A/B，别急着怀疑参数）。接线：两台变送器的 `24V`/`0V` 并联接整车 24 V；`A`/`B`/`0V` 并联接到接 C 板 USART1（外壳丝印 `UART2`，4 针 `1:RXD PB7、2:TXD PA9、3:GND、4:5V`，TX/RX 交叉）的那 1 块 EKT010（3.3–5 V 宽压版可直接接丝印 `UART2` 5 V，若遇通信异常改接 8 针口第 4 脚 3.3 V）。
- 默认串口 9600-8-N-1。注意 dart-fw 里 USART1 目前默认配 115200，驱动接入时二选一统一（改固件波特率或用专用指令把变送器改成 115200）。标准 Modbus-RTU 问答模式，支持功能码 0x03（读）、0x06（写单个）、0x10（写多个）。
- **改站号/波特率的坑**：寄存器 09（站号）、10（波特率）只读，Modbus 写无效；必须用专用 5 字节 HEX 指令，且仅在上电 30 秒内有效（超时不响应，需重新上电）。改地址时务必只单独接 1 台变送器（两台都在线会被同时改掉）：
  - 改站号：`C4 3B AA 55 <站号>`（范围 0x01–0x63），原样返回即成功。2 号改站号 2：`C4 3B AA 55 02`。
  - 改波特率：`C4 3B A9 56 <code>`（00=4800、01=9600 默认、02=19200、03=38400、04=57600、05=115200），原样返回即成功。例改 115200：`C4 3B A9 56 05`。
- 寄存器速查（十进制地址）：
  - 01 小数点位（0–3）；
  - 02/03 读数：11=0 时 02 为正负号（0 正/1 负）、03 为无符号显示值（0–65000）；11=1（3412 排列）或 11=2（1234 排列）时 02+03 合为 32 位有符号整数（−999999~9999999）；
  - 04/05 零点/满值标定（用 06 或 10 单独写；例：空载写零点 `01 10 00 04 00 01 02 00 00 A7 D4`，挂 1000 砝码写满值 `01 10 00 05 00 01 02 03 E8 A6 BB`）；
  - 06 滤波系数（1–9）；
  - 07 AD 转换速度（0=10 Hz、1=20 Hz、2=80 Hz；拉皮筋建议设 2）；
  - 08 零点跟踪范围（0–10，0 不跟踪；测拉力建议设 0 防慢漂归零）；
  - 09/10 站号/波特率（只读，1–99 / 0–5）；
  - 11 显示值类型（0=Word、1=Signed Long 3412、2=Signed Long 1234）。
- 读数建议一次读 02 起 2 个寄存器直接拿到带符号数值：`<站号> 03 00 02 00 02 + CRC`（站号 1 完整帧 `01 03 00 02 00 02 65 CB`）。
- 常用帧（CRC16 已逐帧核验，站号 1/2 差一个地址字节，CRC 不同，别手改地址不重算）：
  - 读 02 起 2 个（带符号读数）：`01 03 00 02 00 02 65 CB` / `02 03 00 02 00 02 65 F8`；
  - 读 09–10（复核站号和波特率）：`01 03 00 09 00 02 14 09` / `02 03 00 09 00 02 14 3A`；
  - 写 07=2（80 Hz）：`01 06 00 07 00 02 B9 CA` / `02 06 00 07 00 02 B9 F9`；
  - 写 08=0（关零点跟踪）：`01 06 00 08 00 00 08 08` / `02 06 00 08 00 00 08 3B`；
  - 06 写零点 0、写满值 1000（站号 1）：`01 06 00 04 00 00 C8 0B`、`01 06 00 05 03 E8 99 75`（说明书里用 0x10 的那两条 `A7 D4`/`A6 BB` 也核过）。
- 改地址工具：`plans/tasks/ektx010-set-address.py`（pyserial，循环重发覆盖上电 30 秒窗口，不赌手速）。用法：`python plans\tasks\ektx010-set-address.py --addr 2`，先运行、看到"等待上电"再给变送器上电，收到原样返回即成功，随后自动用 0x03 读 09/10 和 02/03 复核；`--baud-code 5` 顺带改 115200（改完自动按新波特率复核），`--config 07=2,08=0` 顺带写参数，`--verify` 只读，`--scan` 在 1–8 号里找谁应答，`--dry-run` 不开串口只看要发什么。改站号时**总线上只接 1 台**（指令不带地址，两台会一起被改）。
  - 解释器用 `C:\Users\Lenovo\AppData\Local\Programs\Python\Python311\python.exe`（`python` 在 PowerShell 里指向它，pyserial 3.5 已装）；`xrobot\.venv` 里没有 pyserial，bash 里的 `python` 也不是同一个，跑脚本别用错。
  - 现场若用串口助手手动发（9600-8-N-1，HEX），同样先点"发送"循环或按住连发，再上电。
- 波特率建议先不动：想统一到 115200 要两台各占一次上电窗口单独改，收益为零——两台每拍 2 个寄存器、20~80 Hz，9600 上不到 200 B/s。驱动任务里把 `MX_USART1_UART_Init` 的 115200 改 9600（`Core/Src/main.c`，PA9=TX、PB7=RX 已在 ioc 里锁好）就行，改固件一行比改两台设备省事。
- 端口冲突要提前定：USART1 现在空着，但"其他设备和接口"记着视觉接 USB 后日志要挪 UART1。485 占 USART1 与那条计划冲突，视觉上车前得二选一（日志改走别的口，或 485 换口）；本轮不动，先按 USART1 接。


### 其他设备和接口
- yaw：M2006，CAN2 0x202（放 CAN1 会和左滑块冲突）；丝杠 SFUR1204 导程 4 mm，滑台 310 mm，0~12° 只往一边转；没装。CAN1 现在每毫秒 4 帧（负载约一半），所以 6020 和 yaw 都放 CAN2（PB5/PB6）。
- 拉力传感器（原 HX711 方案，2026-11-22 起改为 485 变送器，本节留作备查）：两个 PBCL-03（150 kg，2 mV/V）装在皮筋两端，并联接一块 HX711（按线上标签：E+ 接 E+，E− 接 E−，S+ 接 A+，S− 接 A−，屏蔽线接 GND）。HX711 接 8 针口：第 8 针 PF0 当 SCK，第 6 针 PF1 当 DT，第 4 针 3.3 V，第 2 针 GND；写读数任务时关掉 PF1 原来的中断。并联读数怎么换算成合力要靠标定。变送器 PBBS02 不接（C 板没有引出的 ADC 脚，只有板上测电池电压的 PF10）。
- C 板端口：USB CDC 现在是调试日志；视觉以后接 USB，日志要挪到 UART1，所以 UART1 不给别的设备（2026-11-22 例外：485 拉力变送器先占 USART1，见"拉力变送器协议要点"末尾的端口冲突提醒，视觉上车前要重定）。UART6 是裁判系统。
- M3508（C620）：空载 482 rpm、0.78 A；额定 3 N·m、10 A；堵转 4.5 N·m。
- 不停机查外设：`openocd ... -c "init" -c "mdw <地址> <个数>" -c "exit"`。TIM1 在 0x40010000，TIM8 在 0x40010400，GPIOE 在 0x40021000，GPIOI 在 0x40022000；CAN1 ESR 在 0x40006418，CAN2 ESR 在 0x40006818，第 16~23 位是发送错误计数，LEC=3 是总线上没人应答。
- 10-22 第一发：3i 固件、pitch 在 −25.12 mm，整套流程没故障，飞约 23 m，发射机构没撞滑块。直不直、落点、初速都没测（估 15~25 m/s）。新 CAD 在百度网盘“27飞镖系统”，仿真没跟上新机械。

## 操作速查（DR16 遥控器，3q4 固件）

- 右拨杆：下无力，中手动，上自动。没接裁判系统时自动模式也能用。
- 手动时左拨杆选组：
  - 上，瞄准：右摇杆纵向是 pitch，左摇杆横向是 yaw（没装）。
  - 中，滑块和锁止：右摇杆纵向是滑块，左摇杆横向是锁止。
  - 下，装弹：左摇杆横向是摆臂，右摇杆纵向是推杆（往上推是下探）。
- 摇杆死区 5%（摆臂 15%，死区外 1.5 次方）。拨轮要到 ±0.95 以上、连续 2 s 才算一次，每次保持只触发一次。
- 拨轮往上：瞄准组 pitch 回零；滑块组滑块回零；装弹组自动取镖一发（第一发左边，以后左右轮流；放镖以前不许取下一发）。
- 拨轮往下：滑块组没锁住就上膛、已锁住就退膛；装弹组切换磁铁（通电最多 3 s，也是取镖以后的放镖）。
- 自动模式：左拨杆从中拨到上是单发，从中拨到下是连发（没装换弹被拒绝）。
- 手动模式下流程运行中，左摇杆横向或右摇杆纵向超过 0.1、改左拨杆、遥控器掉线都会取消流程，交回手动；从自动切到手动也取消。
- 故障复位：右拨杆拨到下保持 1 s 以上，再拨回中。
- 没回零的轴只能往回零方向慢慢点动。

## 单发操作流程（给用户写步骤照这个）

1. 上电：锁止舵机立刻转到锁死，推杆收到最上面，手离开夹爪和推杆。开机锁止状态“未知”，打不开夹爪，是故意的。
2. 滑块回零：右拨杆中、左拨杆中，拨轮往上 2 s；之后第 5 行 `home=1/1/…`、`sl≈367`。
3. pitch 回零和瞄准：pitch 先在离上端 1~2 cm 以内（断电时手推）；左拨杆上、拨轮往上 2 s，回零后 `pi=95.00`；再用右摇杆调到要打的位置，松手就地保持。
4. 上膛：左拨杆中，拨轮往下 2 s，17~20 s。`step=` 依次是探测（只在未知时）、张开夹爪、滑块下到锁止位上方、滑块慢压（找底、退 1.5 mm）、锁止（至少 0.6 s）、锁止确认（上抬 20 mm，电流要降到上限的 1/4 以下）、滑块回位；最后 `latch=1`、`step=空闲`。
5. 放镖：先切无力（右拨杆下）再放镖，放完手离开。
6. 发射：确认前方和靶附近没人。左拨杆在中，右拨杆拨到上，再把左拨杆从中拨到上；约 1 s 后 `latch=2`、`darts=0`。发不出去先切无力取下镖，看 `fault`、`step` 再退膛，上着膛不断电。
7. 退膛：已锁住时左拨杆中、拨轮往下 2 s，约 17 s，最后 `latch=2`、夹爪张开。
8. 中止：右拨杆拨到下，流程暂停，滑块原地托着。
9. 脱困（只在滑块托着没锁住的发射机构时用）：左拨杆中，右拨杆拨到下数 3 秒，右摇杆往上推住，再把右拨杆拨回中，滑块回到最上面再松手，然后再断电。滑块托着时绝对不能断电：皮筋会把发射机构连同滑块拉上去撞顶。
10. 收车：先在瞄准组把 pitch 开到 95，再右拨杆拨到下、断电；上着膛先退膛。

## 排查

- 停在“慢压”：`fault=下压被挡住` 是没推着发射机构走够 2 mm 就压不动；`fault=压到最低也没碰到底` 是到了名义硬底下面 40 mm；`fault=步骤超时` 是超过 8 s。先看探测下行时的 `I=`，下行就贴着上限是力不够。
- 停在“上膛：锁止”、步骤超时：滑块被皮筋顶回去超过 1 mm，或舵机没转到位。停在“锁止确认”、`fault=发射机构没有锁住`：上抬后电流还高，夹爪没卡住，查舵机是否到 1500 µs、PM60S 是否卡死、舵机电源。
- 已经 `latch=1` 才不回位：回位 6 s 超时，这时已锁住，滑块断力不再托着。托着时先别断电，按脱困处理；底的读数变了多半是顶上结构变了。
- `fault=左右滑块不同步`：左右差超过 5 mm。`fault=电机离线`：有装了的电机掉线。
- `fault=回零走完全程也没碰到头`：pitch 联轴器多半打滑了。回零停在半路（离挡块还远就 `home` 变 1）：起点太低误判到头，断电手推到上端附近再回零。
- `fault=输入无效`：有轴锁存了别的故障（例如回零超过 90 s），复位以后那根轴要重新回零。
- 停在“瞄准：等 yaw / pitch 到位”、步骤超时：pitch 20 s 内没在保持位置 0.5 mm 以内停稳，看是不是被推着或在抖。发射被拒、`fault=轴未回零`：断过电要重新回零。
- 6020 不在线：`bus` 一直 0 是总线上没帧（查线、终端电阻、6020 的电）；`bus` 在涨是有帧但 ID 不对（查拨码）；`cmd` 在变、`act` 约 0 是电流环没开。

## 状态打印（每秒一组，都以 `Dart` 开头，完整说明见 README“状态打印”）

1. `mode=`（0 无力，1 手动，2 自动）`fault=` `darts=` `home=`（全部回零）`latch=`（0 未知，1 已锁住，2 已放开）。
2. `step=`：当前步骤。
3. `remote ok= clr= bad=`：`ok` 每秒涨约 73，另两个应为 0。
4. `sw R= L=`、四个摇杆（右 x、右 y、左 x、左 y）、`wheel`。
5. `online=`、`home=`（左滑块、右滑块、pitch、yaw、摆臂）、`sl=左/右mm`、滑块电流 `I=`（上限 10326）、`pi=`（没回零时不是真坐标）、`pI=`、`yaw=`；没装的设备带 `[X]`。
6. `arm=`（摆臂角 °）`raw=`（编码器原始值）`lock=角度/脉宽` `crank=`（推杆脉宽 µs，未标定时带 `[R]`）`mag=`（1 是通电放开的命令）、控制线程耗时 `tick 平均/最长us`（约 300~430 µs，1 ms 一拍）、`late=`。
7. `pitch cmd= act= rpm=`：指令、电调回报的实际电流（同一原始单位）、转子转速。
8. `arm cmd= act= rpm= tmp= stall= bus=`：摆臂限流后的指令和实际电流（±16384 对应 ±3 A）、输出轴转速、温度 °C、堵转限流中为 1、CAN2 开机以来收到的帧数（在线时每秒涨约 1000）。
9. `ref seen= stage= rem= gate= launch= tgt= cd= hit= rc= est= ovr= try=`：裁判和比赛流程状态（`stage` −1 未知、0 未开始、1 准备、2 自检、3 倒计时、4 比赛中、5 结算）。
10. `shot n= pi= bot= hold= chk= wait=`：每发一行，只打一次（3j）。

## 待问

先查资料，一次只问一个会改变实现的问题。
- 第一发：直不直、落点、初速、录像（检录要 5 m 视频）。
- 考核细则其余部分：截止时间、现场考还是交视频、每项限不限时、8 发中间能不能手放、第 3 项多少分；靶的高度和倾角要从规则图 4-13 或场地图纸量。
- 机械：射程怎么调（调发射力的机构）；pitch 联轴器怎么修的、要不要换、能不能在上端装限位开关或下端加能顶 1000 N 的挡块（免得回零前手推）；yaw 什么时候装；摆臂长度和重量；皮筋自然长度“内圈 650 / 外圈 800”的意思。
- 拉力传感器接线和标定进度；镖体组能做几发一样的镖。
- 防撞块 10-19 到 10-20 之间挪过没有（底从 −299 变成 −317）。
- 视觉：协议示例字节已由 v1.1 勘误；相机随 yaw 转已确认；`alignment_hold_threshold_rad` 已改 0.0026（0.149°）；`t_offset` 恒 0 为配置而非大端；实测噪声 std 0.0046°；BIAO 经 bridge PTY 接入与 5m 标定/收敛/离线/符号矛盾均已验证（`gain=+945`）；**仍需现场确认**：`orientation_yaw=-1.23°` 是否与炮筒真实正前方一致（绿线/沿炮筒或实打核对）、±280 mm 再捕获、坏 CRC 直测（可选）、25 m 亮度/HSV/曝光与实车固定靶验收；清单在 `rules-2027-dart.md` 第五节第 12 条与 `plans/tasks/5m-vision-yaw-aim-final.md` 第六节。

## 目录

| 路径 | 内容 |
|---|---|
| `dart-fw\` | 固件工程（QDU bsp-dev-c 克隆），机器人配置 `User\RobotConfig\artisans_dart.yaml`（pitch 在 CAN1，推杆 `pwm_tim1_ch1`（5i 起 C1），电磁铁 `pwm_tim1_ch3`，蜂鸣器 `pwm_tim4_ch3`，裁判 `usart6`）；`User\xrobot_main.hpp` 由配置生成（5j 当轮离线生成，勿手改且勿跑 `xrobot setup`） |
| `dart-fw\Modules\local\DartLauncher\` | XRobot 模块：`src\` 纯逻辑，`src\hw\` 适配层，`test\host_test.cpp` 主机测试，`tools\fake_referee.py` 假裁判，`patches\` Referee 补丁 |
| `plans\tasks\` | Codex 任务文件（2h~3q4），`diagnostics\` 是 SWD 追踪和串口原始数据 |
| `plans\rules-2027-dart.md` | 规则摘要、长期计划、考核、通信协议 |
| `plans\vision-protocol-v1.0-20261031.md` | 视觉组的通信协议原文 |
| `plans\hw-wiring-tasks.html`、`plans\mech-magnet-test.html` | HX711 接线和磁铁测试的回填表 |
| `rules\md\` | 规则手册、制作规范、C 板手册、M3508 和 GM6020 说明书的 md 版，很长，只按行号读 |
| `.backup\` | 交接和配置的旧版本 |

## 提交记录（最近；更早的在旧交接）

| 任务 | DartLauncher | dart-fw | 内容 |
|---|---|---|---|
| 3l | `03cd2b0` | `498b18a` | 磁铁继电器：通电限时 3 s，低电平触发；11-11 台架通过 |
| 3m / 3n | 3m 最后 `a438756`，3n `bd18d84` | `d2fb146`、`60d63ec` | 摆臂电流上限 2.0 A、堵转保护、温度打印；推杆原始脉宽上限 2500 µs |
| 3p | `89b947b` … `2cc1764` | `35c0c19` … `be3d3ee` | 摆臂六轮：点动推目标不清积分、温度降额的堵转限值、重力和摩擦前馈、松手电流连续、摆臂摇杆死区；23:43 追踪验收。主机测试 21702 |
| 3q / 3q2 | `be9af19` | `dca77fb` | 推杆标定，`kLoadCalibrated` 挡住自动换弹，`MoveTo`，自动取镖试运行（先左后右、取起放回）。主机测试 22028 |
| 3q3 | `792894d` | `0333670` | 取镖位置按手动实测改，卡住先加大推力。主机测试 22033；当轮上车：左边稳定，右边高约 0.5° |
| 3q4 | `bc27634` | `bec71d5` | 一次一发、左右轮流，推杆只伸一次并慢慢抬起，放镖前不许取下一发，右镖座降到 46.38°。主机测试 22036；未烧 |
| 3r | `0323ca8` | `31397c0` | 增加装填标定集中读数和现场测量说明；主机测试 22036、ARM 编译和完整固件编译通过，无模块新警告；未烧、三个位置仍待现场测量 |
| 3s | `dbfea3a` | `f6f7013` | 修复向中间点动松手保持，右取镖 46.38°→46.18°；主机测试 22072、ARM 和完整固件编译通过；11-14 用户确认已烧录，右侧松手回弹后稳定，运动颤动另行诊断，左侧保持与取镖对准待实测 |
| 3t | 沿用 `dbfea3a` | `5c1cf2d` | 配置 VS Code 默认编译与 OpenOCD 烧录任务；根目录配置同步保存，任务参数构建通过，ELF 未变；快捷键与实机烧录待验证 |
| 11-14 现场诊断 | 沿用 `dbfea3a` | 沿用 `5c1cf2d` | 更新只读追踪脚本的 3s ELF 绑定，语法、帮助入口及 26 项地址/字段核对通过；用户完成 2030 点采样，新增运动颤动诊断记录并更新交接；本轮未修改控制代码、未重编译固件，根目录文件无 Git，未新增提交 |
| 3u | `5be996c` | `d38c85b` | 平滑摩擦撤除与超速泄积分的转速判据，50 ms 时间常数；两项旧控制复现失败后修复，主机 22108 项、ARM 与完整固件编译通过；追踪脚本新 ELF 的 32 项地址/字段、哈希与解码核对通过；既有 46.35° 修改保留未提交；11-14 用户确认颤动已解决，双侧保持和软限位减速待专项反馈 |
| 11-14 装填位置标定 | `114fad6` | `128f0de` | 现场确认 `kLoadPosition=-0.20250 m`（左 −202.86 / 右 −202.14 mm）；主机测试 22115、ARM 与完整 CMake debug 编译通过；`kCrankSeat`、`kStandby` 未测，自动换弹保持关闭，未烧录 |
| 11-14 放镖续测交接 | 沿用 `114fad6` | 沿用 `128f0de` | 最新实测 −0.19979 m / 1835 µs（1.20116 rad），摆臂 2.24°；用户确认通电释放后留在座内、收杆没有带起，并说明留间隙下落卡座的机制。最新参数尚未回填，待测左右待命角；本轮只更新根目录交接与 3r 证据记录，未编译、未烧录，无新增提交 |
| 11-14 三项装填参数回填 | `2aa57ac` | `ca477af` | 最新近 0° 放镖 −0.19720 m / 1830 µs、统一待命角 36.16°；源码与同步模块主机回归均 22151 项，ARM 单文件与完整 debug 编译通过，ELF 离线参数核对通过；自动换弹关闭，未烧录。既有右取镖 46.35° 修改保留未提交，镜像沿用 46.18°；根目录交接与 3r 证据已更新 |
| 3v | `8b94f38` | `eaf88d1` | 独立自动装填：持镖后同一正向 2 s 手势转入装填，库存交接后执行已有落座、收杆、找底锁止确认与回位，不发射、不预取。源码与同步模块主机 28565 项、ARM 单文件与完整 debug 编译通过；连发换弹仍关闭，未烧录；参数版左右取镖及手动待命已由用户确认通过 |
| 3v 下探行程修正 | `35ece11` | `0282413` | 用户报告独立装填下探需 2150 µs，将放镖目标从 1830 改至 2150 µs；旧 PWM 断言复现失败后修正，源码及模块主机 28565 项、ARM 与完整 debug 编译通过；未烧录，新深度释放收杆及整套流程待验，滑块下压过深仍待对应日志 |
| 11-14 独立装填交接整理 | 沿用 `35ece11` | 沿用 `0282413` | 明确 1830 µs 独立装填现场未通过、2150 µs 新版待烧录和现场验收、滑块下压过深待日志定位，当前姿态及脱困状态待现场确认；仅更新本交接，回读核对通过，未重新构建或烧录；根目录无 Git，无新增提交 |
| 3w | `84eafc2` | `6c50b18` | 用户确认独立装填下放到 2150 µs 后停住，磁铁保持断电吸持；队列只执行前七步，保留持镖库存、推杆目标与滑块托持。源码与同步模块主机均 32496 项、ARM 与完整 debug 编译通过；未烧录，停止位置与保持待现场验证，详见 `plans/tasks/3w-load-lowered-stop.md` |
| 3x | `11cbad2` | `1a0dc4d` | 用户反馈放镖左偏约 2–3 mm，按要求将装填摆臂目标设为向右 +0.5°；源码与同步模块主机均 32496 项、ARM 与完整 debug 编译通过，未烧录；实际横向对准及下放保持待现场验证，详见 `plans/tasks/3x-load-arm-right-half-degree.md` |
| 3y | `c978a0d` | `67c8882` | 用户自行将源码目标改为 5°、串口仍约 0.66°；定位为固件模块仍锁定 0.5°，已提交同步并重编译，直接读取 ELF 装填步骤表确认 5.000000°。源码及模块主机均 32499 项、ARM 与完整 debug 编译通过，未烧录；5° 实际位置和对准待现场验证，见 `plans/tasks/3y-load-arm-five-degree-sync.md` |
| 3z | `dd79323` | `15656d0` | 用户确认 2° 刚好，要求恢复完整自动装填并在推杆到底后才通电；增加 0.6 s 下放后等待，源码及同步模块主机均 30504 项、ARM 与完整 debug 编译通过，ELF 步骤表核对 2°、2150 µs、0.6 s；未烧录，见 `plans/tasks/3z-load-complete-after-crank-settle.md` |
| 4a | `5021794` | `a0a0db0` | 右取镖后放镖 +1.5°、左侧 +2.0°，吸住时记录来源，库存交接及取消重做保留来源；源码及模块主机 30517 项、完整 debug 编译通过，已烧录校验复位，Flash 两段 219380 字节与 ELF 读回相同。烧录脚本保存 profile 异常已用独立读回核验；复位后需回零，左右落点待现场验证，见 `plans/tasks/4a-right-load-arm-one-half-degree.md` |
| 11-14 自动装填现场反馈 | 沿用 `5021794` | 沿用 `a0a0db0` | 用户反馈”现在自动装填大概没问题了”，独立自动装填记为现场初步通过；保持左右放镖 +2.0°／+1.5°、2150 µs 与 0.6 s 等待，自动连发换弹继续关闭。仅更新交接，回读核对；未改代码、未重新编译或烧录，根目录无 Git，无新增提交 |
| 4b | `c018dd6` | — | 打开 `kLoadCalibrated=true` 启用自动换弹；源码及同步模块主机均 30517 项、ARM 与完整 debug 编译通过；固件 `04B2B06E…67B6E` 编译就绪未烧录；连发手势右拨杆上→左拨杆中拨到下，分侧成功率、落点与连发流程稳定性待现场验证，见 `plans/tasks/4b-enable-automatic-reload.md` |
| 4c | `9174faf` | `f8e4f3a` | 发射座和左镖座各一发，首次手动触发后预取、发射并自动装填第二发，等待再次手动触发；源码及同步模块主机均 30536 项，ARM 单文件和完整 debug 编译通过；用户确认 `B17D71A9…778762A7` 已烧录，现场反馈自动取镖偏高、未取到镖，见 `plans/tasks/4c-manual-two-shot-test.md` |
| 4d | `322e39b` | `2c76594` | 自动取镖改为下探前磁铁断电，下探步骤完成后等待 0.5 s 再慢抬，与手动取镖目标及等待一致；源码及同步模块主机均 30834 项、ARM 与完整 debug 编译通过；未烧录，待现场检查取镖吸牢与避碰，见 `plans/tasks/4d-align-auto-fetch.md` |
| 4e | `00e2e1c` | `4217459` | 右侧 HX711 PB12/PB13、A/128，监控约每秒输出有符号原始值及更新/次数/年龄；源码与同步模块协议测试均 2193 项，现有回归均 30834 项，ARM 检查、完整 debug 编译及 ELF 核对通过；未烧录、未标定，待现场看空载与轻拉数据，见 `plans/tasks/4e-right-hx711-readout.md` |
| 4f 计划（11-16） | 沿用 `00e2e1c` | 沿用 `4217459` | 用户确认两发可执行，发射震动会震掉已抬起的下一发；已写 `plans/tasks/4f-delayed-lift-auto-home.md`，规划低位吸住等发射后慢抬、一次启动自动归零及连续两发。计划与交接回读核对；未改控制代码、未测试、未构建、未烧录，根目录无 Git，无新增提交 |
| Gemini 全面接手（11-21） | 沿用 `00e2e1c`（+6 文件未提交） | 沿用 `4217459` | 通读交接、WorkBuddy 记忆、`dart-fw/AGENTS.md`、2027 规则与长期计划、`DartLauncher README` 及 4f 计划；核实 4f 未提交改动（6 文件，`diff -w` +278/−81，工作区 CRLF 需提交前转回 LF）、Referee 3c 补丁及 4e ELF 哈希，将 `handoff.md` 更新为 Gemini 全面接手版本；未改控制代码、未重编译、未烧录，根目录无 Git，无新增提交 |
| 4f 收口（11-22） | `5f758fe2ddc8337ffa34c2d15ccdc07149e59b0e` | `c154c462d6d591ac570dea47941c9558de344779` | 解除 pitch 堵转回零阻塞后接入普通全自动启动自动归零协调（`MatchFlow` + `LauncherHardware` 停机交接/取消/`SliderMustHold` 拒绝闭环），合并既有两段预取低位保持与连续两发；源码与同步副本主机回归均 `31539 checks` + `2193 HX711 checks`、`xrobot format --check` 与 `cmake --build --preset debug` 通过，两轮审查 `VERDICT: APPROVED`；新 ELF `7A2D2584…367A44D` 未烧录，原 4e 已备份为 `build/DevC-00e2e1c-before-4f.elf`；同步记录 4e 硬件改 EKT010 + RS485（USART1 PA9/PB7，本轮未改代码） |
| 4j（11-24） | `17566ccb`（隔离分支，未合入实车调参） | 未提交 | 启用 `kYawInstalled=true`（CAN2、C610 电调 ID 2/`0x202`），实现双端寻端回中与 4f 自动回零集成，两轮审查 `APPROVED`。现场实测 `span=43.375rev`，并将 `kYawHomeSpeed=7200 rpm`、`kYawCenterSpeed=6000 rpm`、`kManualYawSpeed=4800 rpm`、`kYawPos.kp=0.06` 实车调稳，回中无超调直接停住；同步模块主机 `PASS: 1533678 checks`，`DevC.elf` SHA-256 `f9ed1a66…46efc51` 已烧录通过，见 `plans/tasks/4j-yaw-dual-end-final-v2.md` |
| 5g/5h/5i/5j（2026-12-15） | 沿用 `32a5016` + 未提交 | 沿用 `e4f6f98`（`artisans_dart.yaml` 5i 改动未提交） | 5g 半自动、5h 探测/补回零、5i 推杆 C1、5j 四发闭环+蜂鸣器报警均在模块工作副本未提交；5j 当轮 host `1534837` + HX711 `2193`、固件构建通过、reviewer `APPROVED`，待烧录实车验收；未 push、未开 PR |
| 5k（2026-12-15） | `32a5016`（本地 checkpoint `c0efe56`） | 沿用 `e4f6f98`（未新增提交） | 视觉协议 v1.1 修订（`plans/vision-protocol-v1.1.md`）、固件只读视觉帧接入（`vision_frame`、`TelemetryVision 0x12`、`Dart vis` 行）、DartStudio 视觉显示与 `bridge_agent --vision-pty`、`fake_vision.py`；host `1534902` + HX711 `2193`、`DevC.elf` SHA-256 `98b86904280d6b7d5553cf6aab3848bfdf8f29335a2562512bb8d1b407692141`、DartStudio 18 tests OK、reviewer `APPROVED`；2026-12-19 串口日志含 `Dart vis` 行确认已烧录上板，待台架/实车验收 |
| DartStudio 上传 GitHub（2026-12-15） | — | — | worker 将 `tools/dart_studio` 13 个文件提交并 push 到 `li718peizhe/feibiao` main（commit `b3feb9e0f7a6f48ebeaec9a0573aed713e0008f2`，未强推；5k 对 DartStudio 的改动当时尚未 push） |
| 视觉交接上传（2026-12-19） | 沿用 `32a5016` + 未提交（固件仍在工作副本） | — | 三次 push 到 `li718peizhe/feibiao` main：`02e0f68`（DartStudio 5k 版 6 个文件改动，13 个文件与本机逐一致，unittest 18 OK）、`f33cc9e`（`tools/fake_vision.py`，字节一致、`--selftest` 0、首帧与 v1.1 示例 1 一致）、`dc2ba04`（`plans/vision-protocol-v1.1.md` + 5k 三份任务文档）。视觉侧自此交视觉组；固件视觉接入仍留在工作副本待台架/实车验收 |
| 固件 checkpoint + 源码上传（2026-12-19） | **`c0efe56`**（`snapshot/local-working-copy`） | 沿用 `e4f6f98`（未新增提交） | 模块本地 checkpoint：30 文件 `+2799/−159`（新增 `actuator_control`、`buzzer_pattern`、`vision_frame`、`tools/fake_vision.py`），工作区干净；**未 push origin、未同步 `xrobot-local`**。同日把该快照推到 `li718peizhe/feibiao` main `c6f1689`（51 文件 `+6740/−168`，75 个源码文件 SHA256 与本机逐一致，含 5d–5l 定稿文档；`patches/`、`build-host/` 未上传） |
| 5m（2026-12-20） | **`51cc93e`**（`snapshot/local-working-copy`） | 沿用 `e4f6f98`（未新增提交） | 视觉 yaw 增量闭环瞄准：新增 `vision_aim.*`、`ParamId 45/46`（`VisionYawGain` 初版默认 0、`VisionAimTolerance` 0.15°）、`LauncherHardware::UpdateVisionAim`（`RampTo` 限速、门控、3 帧平均、最多 3 次、软限位 `give_up_`、稀疏 ≤64 B 日志）、`TestFiveM` 与 README；9 文件 `+1034/−4`。host `1535009 checks` + HX711 `2193`、纯逻辑依赖零输出、固件构建通过（`text 257720/data 552/bss 100552`，RAM `35568 B`/FLASH `258284 B`），ELF 19:42 `306dec1b…`、19:53 独立重建 `0f2fa825…`（同尺寸不同哈希），reviewer 轮次 1 `APPROVED`（报告 `plans/tasks/5m-vision-yaw-aim-review-r1.md`）；已在板完成台架标定与收敛/安全验证，未实车，未 push/未开 PR |
| 5m 阶段 5（2026-12-20） | **`68fee8c`**（`snapshot/local-working-copy`） | 沿用 `e4f6f98`（未新增提交） | 标定值固化：`kVisionYawGain` 默认 0→945.0、`TestFiveM` 默认断言同步、README 更新（3 文件 `+23/−18`）；host `1535010 checks` + HX711 `2193`、纯逻辑依赖零输出、固件构建通过（RAM `35568 B`/FLASH `258284 B`），`DevC.elf` SHA-256 `75f91797d469a36ffc98f5215a328c9feec03f3f3eb29b7fcb6a3c47a8a61ce2`（21:10:39）；reviewer 轮次 2 `APPROVED`（`plans/tasks/5m-vision-yaw-aim-review-r2.md`）；未 push/未开 PR |
| 5n（2026-12-20） | **`c9d8eb7`**（`snapshot/local-working-copy`） | 沿用 `e4f6f98`（未新增提交） | 装填放置热修：`kLoadPosition -0.15760→-0.15820 m`、新增 `kLoadAngle=Radians(2.2)`（原 +2.5°）、步骤名/测试/README 同步（4 文件 `+23/−22`）；host `1534997 checks` + HX711 `2193`、纯逻辑依赖零输出、固件构建通过（RAM `35568 B`/FLASH `258284 B`），`DevC.elf` SHA-256 `f0934f80aec50b4e72a6e9192b6e099d0e975232c885c1037e0ba2fad4587eb3`（22:21:55）；已用 100 kHz `halt`+BIN 序列烧录并 verify 258284 字节成功，待四发连发复测；未 push/未开 PR |
| 5q（2026-12-24） | **`13dbd82`**（`snapshot/local-working-copy`） | 沿用 `e4f6f98`（未新增提交） | 拉力瞄准闭环 + DartStudio 拉力控制页：新增 `tension_aim.*`、`ParamId 48/49/50`（目标 N / 容差 / 增益）、门控（手动 Aim、`latch=Released`、流程空闲、下降沿 `HoldPosition`）、UI 15–25 m 滑条→占位映射→`param_set 48`、可编辑映射表与 15 m 超限位提示；host `1535123 checks` + HX711 `2193`、纯逻辑依赖零输出、构建零错（RAM 35720 B / FLASH 264716 B），ELF `298eb564…d765ce`、BIN 264716 B `c1cdd0de…7fd850`；主对话代行独立复核 `APPROVED`（`plans/tasks/5q-tension-aim-closed-loop-review-r1.md`；opencode reviewer 两次与 worker reviewer codex/dsh 一次均因模型错误未完成）；已推 `li718peizhe/feibiao` main：`0930962`（feat 5q）+ `75baa9f`（fix：恢复 BIAO 相机面板/遥测卡/`vision.js` 引用并与 5q 拉力页三方合并，`vision.js` 未改）+ `08c5170`（fix：修复拉力页卡片裁切与右栏 tab 溢出）；小电脑 `~/feibiao` 已到 `b391830`，保留本地 6 个修改文件与未跟踪 telemetry，BIAO/bridge/studio 已起（8760/8761/8766），板上已见 48..50（推测已烧 5q），待 5r 烧录与台架验收；未开 PR |
| 5r（2026-12-24） | **`f6bbb35`**（`snapshot/local-working-copy`） | 沿用 `e4f6f98`（未新增提交） | 修复 5q 拉力闭环：`MotorAxis::TrackRamp`、48..50 白名单 + `pending_tension_only_` 提交 + `tension_target_seq_`、`TensionAim` `Disabled/Track/Confirm/Hold`（EMA α=0.5、比例调速 1.5~10 mm/s、lead 25 mm、Confirm 停稳 100 ms + 延时 200 ms + 3 帧 + 最多 2 次补调）、`latch==Latched` 门控 + 单次武装 + 下降沿 `HoldPosition`、UI 8 项门控与连续状态徽章/提示；13 文件 `+1039/−444`；host `1535229 checks` + HX711 `2193`、纯逻辑依赖零输出、构建零错零模块警告（RAM 35752 B / FLASH 266068 B），ELF `6ed7ea2a…23644`（9,947,776 B）、BIN 266068 B `6bcf30de…2a1885`；审查 `APPROVED`（主对话独立复核，报告 `plans/tasks/5r-tension-control-latched-continuous-review-r1.md`，无 P0/P1；P2：10 ms 提交窗口、UI 摇杆门控 0.05 比固件死区 0.10 更严、RS485 滞后可调小 50、UI 徽章为推断）；已推 `li718peizhe/feibiao` main `b391830`（父 `08c5170`，含模块 13 文件 + DartStudio `index.html` + 4 个 5r 文档），小电脑 `~/feibiao` 已到 `b391830` 并保留本地 6 修改文件与 telemetry/records，服务 8760/8761/8766 正常、Chrome 已刷新；待烧录 5r BIN 与台架验收；未开 PR |

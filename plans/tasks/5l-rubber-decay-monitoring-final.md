# 任务 5l 定稿方案：皮筋衰减监测与科研数据档案

- **日期**：2026-12-15
- **任务号**：5l
- **状态**：已规划
- **对应事项**：Orca item 29
- **方案来源**：
  - A 版（主对话）：`plans/tasks/5l-rubber-decay-monitoring-proposal-main.md`
  - B 版（planner）：`plans/tasks/5l-proposal-planner.md`（第 3 次请求 `msg_429a26191a9e` 落盘）
- **执行说明**：按用户指示，这是单独的皮筋衰减计划；**本轮特例只交付定稿（已规划），不派发 worker 实施**。
- **目标工作副本（将来实施时）**：
  - 固件模块：`C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher`（分支 `snapshot/local-working-copy`，基线 `32a5016` + 未提交 5d..5k；**保留现有未提交改动，严禁 `xrobot setup --update`、改 `xrobot.lock`**）
  - 固件外层：`dart-fw`（分支 `dart-launcher`，HEAD `e4f6f98`）
  - 上位机：`C:\Users\Lenovo\Desktop\xrobot\tools\dart_studio`（已上传 GitHub `feibiao main` `b3feb9e` + 本地未 push 的 5k 改动）
  - 文档：`plans/`（不改 `Downloads\电控通信协议.md`）

---

## 1. 方案对比与采纳

| 编号 | 议题 | A 版（主对话） | B 版（planner） | 采纳结论与理由 |
|---|---|---|---|---|
| D1 | 与 5e 的关系 | 5l 吸收 5e 未实施部分，5e 保留为历史参考 | 5l 直接吸收并升级 5e，实施 5l 后 5e 标记由 5l 取代、不再单独实施 | **采纳 B 版**：用户要单独的皮筋衰减计划，避免 5e/5l 两套重叠。 |
| D2 | 三点力快照与 `TelemetryEvent` 扩展 | 50→62 B：F1/lock/unlock 各存双端标量和（3 个值） | **50→68 B**：左右分通道各存 pre/lock/unlock 六值 + wait/bottom/source/flags，前 50 B 不动 | **采纳 B 版**：科研要求“原始双通道完整保留，标量和只是派生列”，68 B ≤112 B 且 50 B 旧录包兼容。 |
| D3 | 连续张力质量消息 | 新增 `0x14`（44 B，50 Hz，含 `interval_ms`、u16 `calibration_id`） | 新增 `0x13`（42 B，20 Hz 上限 + 2 Hz 心跳，含 `active_baud_code`、u32 samples、valid/fresh 分开，无 interval_ms、无 calibration_id） | **合并采纳**：消息号用 B 的 `0x13`；结构采 B（含 baud code、u32 samples、valid/fresh 分开）+ 补回 A/反向审校的 **`left_interval_ms`/`right_interval_ms`**（否则“实际采样间隔”只能用遥测接收节拍近似，不等于传感器轮询间隔）→ **46 B**；`calibration_id` 采 B 由 DartStudio 管理（C 板只发原始/换算值）；节拍采 B（新样本 ≥50 ms 且最高 20 Hz + 500 ms 保底心跳）。 |
| D4 | 连续原始数据落盘策略 | 活动窗口全速写 `samples.jsonl`（锁止/装填前到解锁后 10 s），空闲只内存统计 | `traces/<session_id>.jsonl`：保压段 5 Hz + 离开锁止后 10 s 恢复尾迹 5 Hz；质量统计在内存对所有 0x13 帧聚合，场次封口/每 60 s 刷 `quality_reports/<session>_quality.json`；需要全帧时用现有手动「录包」 | **采纳 B 版**：与科研口径“1000 循环 × ~20 s × 5 Hz ≈ 10 万时间点”一致、半年约 20~40 MB，不会爆盘；全速原始流由既有手动录包能力兜底。 |
| D5 | 档案模块与表结构 | `rubber_monitor.py`：sets/sessions/samples/cycles/holds/calibration + 7 张 CSV | `rubber_archive.py`：`archive_state.json` + sets/sessions/calibrations/param_changes/cycles/traces/quality_reports + CSV + ZIP 档案包（含 manifest 与数据字典） | **采纳 B 版**：关系更完整（标定版本、参数审计、无效原因、归档状态、四级样本量、ZIP 打包）且直接对应商定五类档案表。 |
| D6 | 循环计数 | 防抖后 `2→1` 即计数；`0→1` 记 `resume` 不自动 +1 | `latch_state` 3 帧防抖进入 1 开循环，离开 1（3 帧）封口时**无条件**递增 `global_cycle_id/cycle_count`（含无效/断线），`shot/decock/disconnect_incomplete/manual_offline`，填 `invalid_reasons` | **合并采纳**：采 B 的封口时无条件编号、无效原因、离线补录与 `shot_number ±2 s` 判定；保留 A/反向审校的 **`0(Unknown)→1(Latched)`（重启探测已有锁止）记 `resume_incomplete` 且 `counted=false`**，不自动 +1，防止重启重复计数（用户可手动补记）。 |
| D7 | 标定版本管理 | C 板内 u16 版本号随 8 项参数变更 +1，随 0x14 发送 | DartStudio 管 `calibration_id`（`CAL-YYYYMMDD-NNN`）：收到 `PARAM_INFO` 初始快照或成功修改 `ParamId 37..40` 时自动比对并新建版本，写 `calibrations.jsonl`；全链路记录带 `calibration_id`；检测重启后默认系数与上次不一致 | **采纳 B 版**：C 板不需要存字符串/版本；原始 raw 完整保留，事后可用确定标定版本重算 N；`导出 Diff` 可回填默认值。 |
| D8 | 数据质量统计口径 | 列出指标（有效率、age、采样间隔分位、直方图、错误计数） | 明确 `n_frames/n_new_samples/n_duplicate/n_valid/n_missing/n_stale`、按 `samples` 递增的间隔分位+分箱（`<20,20-50,50-100,100-150,150-250,250-500,≥500 ms`）、age 中位/P95/max、错误增量、`calibration_complete`、论文四级样本量 | **采纳 B 版 + 用 0x13 的 `interval_ms` 计算实际采样间隔**（不依赖遥测接收节拍；接收节拍另作链路统计）。 |
| D9 | 打印方式 | 在现有 `Dart shot` 行尾追 `f1=.. lock=.. f=..` | 另起短行 `Dart shotF n=%u pre=%s lk=%s ul=%sN`（严格 <80 B，左右端按 L/R 分列，无效 `-/-`） | **采纳 B 版**：不挤占 `Dart shot` 行宽（≤115 B）避免 128 B 缓冲截断。 |
| D10 | 前端页名/内容 | 「皮筋衰减」页 | 「皮筋档案」页：试样/场次条、校准版本、手动补录、空载归零、双端观测卡、宏观曲线、质量表、四级样本量、边界声明、CSV/ZIP 导出 | **采纳 B 版**（页名含“皮筋档案”，保留全部功能与术语约束）。 |
| D11 | 安全/兼容红线 | 不改控制/安全、不改 0x12/103 B | 同 A，并明确不改 `vision_frame.*`、`twin.py`、BSP/YAML、不 commit/push | **一致采纳**。 |

---

## 2. 背景与已确认科研口径

1. **研究定位**：多套皮筋、小样本、非平衡、不等时间间隔的纵向观测研究；周期约半年；所有套合计最多约 1000 次循环；实验时间完全不固定；不增加硬件、不开展额外材料实验。
2. **独立试样单元 = 套（Set）**：一套 = 同时装机的一组皮筋，左右两端各接一个力传感器，整套使用/整套更换，不拆分、不跨套共用。皮筋侧数据**只有两端传感器拉力**（raw 与 N），没有长度/应变/温度等。
3. **统计层级**：套（独立单元）→场次（重复观测）→循环（重复观测，可能序列相关）→循环内左右通道与连续采样点（配对、时间相关）；论文分别报告套数、循环数、连续时间点数、双通道观测值数（`2 × 连续时间点数`，配对非独立）。
4. **循环定义**：一次完整拉伸与卸载 = 1 次循环；所有实际发生的循环都计入（发射、退膛、测试上膛都算；数据无效也照样计入，不因无效把后续编号前移）。
5. **四个编号与档案（DartStudio 日志层维护）**：
   - `set_id`（如 `SET-001`，未登记时挂 `SET-UNASSIGNED` 并醒目提示）；`session_id`（如 `SES-20261215-001`，连接真实串口/桥接自动开场、断开或手动结束封口）；`global_cycle_id`（全课题 1,2,3… 永不回退）；`cycle_count`（每套自登记以来 1,2,3…；`known_pre_cycles` 未知为 `null` 不填 0，派生 `estimated_total_cycles = known_pre_cycles + cycle_count`）。
   - `sets.jsonl`：register/update/retire/swap 审计、`registered_at_utc`、`first_used_date`（或 unknown）、`history_known`、`known_pre_cycles`（null）、`batch_source`、`material_note`、`storage_note`、`active`、`replaced_from_set_id`、`note`。
   - `sessions.jsonl`：`session_id`、`set_id`、`started_at_utc/ended_at_utc`、`operator`、`room_env_note`、`transport_mode`、`fw_proto_ver`、`param_schema_hash`、`studio_version`、`active_calibration_id`、`active_baud_code`、`notes`。
   - `calibrations.jsonl`：`calibration_id`（`CAL-YYYYMMDD-NNN`）、`created_at_utc`、`set_id`、`left_zero/left_scale/right_zero/right_scale`、`method`（`boot_default|zero_tare|weight_cal|manual_param_set`）、`operator`、`note`、`param_schema_hash`。
   - `param_changes.jsonl`：`ts_utc`、`session_id`、`set_id`、`event`、`param_id`、`param_name`、`old_val`、`new_val`、`status`、`calibration_id`。
   - `cycles.jsonl`：编号、三套时间（UTC 墙上时间 / `elapsed_days` / `board_ms`）、`prev_cycle_gap_sec`、循环类型与 `data_valid/invalid_reasons`、左右三点观测力（pre/lock/unlock 六值，无效 null）、原始读数（lock/unlock 左右 raw）、保压时长/松弛量/速率、派生列（双端均值/差值 L−R/标量和）、通道质量摘要、`calibration_id`、`param_snapshot`、`trace_file/trace_points`、note。
   - `traces/<session_id>.jsonl`：保压段 + 离开锁止后 10 s 恢复尾迹，5 Hz；每行 `global_cycle_id, set_id, session_id, cycle_count, phase(hold|recovery), ts_utc, board_ms, t_rel_sec, left_raw, right_raw, left_n, right_n, left_age_ms, right_age_ms, left_valid, right_valid, left_samples, right_samples, left_err_total, right_err_total, mean_n, diff_lr_n, scalar_sum_n, calibration_id`。
   - `quality_reports/<session_id>_quality.json`：分通道质量表、直方图、错误增量、`calibration_complete`；四级样本量汇总。
6. **时间**：日历时间（电脑 UTC/本地墙上时钟；检测时钟异常早于历史或 2026-01-01 标 `clock_suspect=true`）、登记后经过时间 `elapsed_days`、同套相邻观测间隔；C 板 `board_ms` 开机计时会复位只作板内时间。
7. **术语**：左端观测力、右端观测力、**双端均值**、**双端差值（L−R）**、**双端标量和**；不把标量和叫“合力”，差值不解释为“传递损耗”；左右是同一套两端配对测力，不是独立样本。
8. **结论边界**：只做宏观观测（描述统计、趋势/时间相关性、重复性、测量不确定度与数据质量）；不认定化学老化机理、不做本构参数反演、不承诺疲劳寿命；阶段 B 建议力 `F_target=(F+F2)/2` 标注为“工程调参参考，非科研结论”。
9. **安全边界**：拉力数据与皮筋参数只用于遥测、日志、档案、统计、人工提示，**绝不接入发射/安全/执行器控制闭环**（不改 `FireBlocker`/`Safety`/`LaunchSequence` 条件与执行器输出）。

**现状**：`tension_port.{hpp,cpp}` 已轮询双站（左 addr=2、右 addr=1），`TensionSnapshot` 已有左右 `raw/samples/timeouts/exceptions/errors/age_ms/valid`；`TelemetryFast` 103 B 尾部已有 `rs485_l/r_raw`、`rs485_l/r_force_x10`（换算仍硬编码 `(raw+5)*20.6`/`(raw+4)*20.6`）；`TelemetryEvent` 50 B；5k 已新增 `TelemetryVision 0x12` 26 B。5e 定稿未实施。DartStudio 尚无皮筋档案/质量分析。

---

## 3. 任务范围与红线

范围（5 阶段）：固件纯逻辑 → 固件适配层 → DartStudio 协议与科研档案后端 → 前端与单测 → 验证。

红线（不做）：
- 不接入任何发射/安全/执行器控制闭环；不改 `Safety`/`LaunchSequence` 状态跳转、`MotorAxis`、`SliderPair`。
- 不改 5k 的 16 B 视觉帧与 `TelemetryVision 0x12`，不改 `vision_frame.*`。
- 不改 `TelemetryFast`（103 B）与 `HelloAck`（8 B）字节结构；`TelemetryEvent` 只尾部扩展并兼容 50 B。
- 不含“串口数据协议大改 / 小电脑双向收发 / C 板报错推上位机监听”（另案）。
- 不改 `twin.py`/`test_twin.py`、BSP/CubeMX/`artisans_dart.yaml`/`libxr_config.yaml`/`xrobot_main.hpp`/`xrobot.lock`、`yaw_geometry.*`；不跑 `xrobot setup --update`；不 commit/push；不改 `Downloads\电控通信协议.md`。

---

## 4. 分阶段改动要点

### 阶段 1：固件纯逻辑（`src/`，纯 C++17，无 LibXR/HAL/FreeRTOS/宏/堆）

- **`src/dart_params.hpp`**：`kTensionLeftZero=-5.0`、`kTensionLeftScale=2.06`、`kTensionRightZero=-4.0`、`kTensionRightScale=2.06`、`kRubberRefF1=0.0`、`kRubberRefF2=0.0`、`kRubberMaxHoldSec=30.0`、`kRubberAgingWarnPct=10.0`、`kTensionFreshMs=250`；`TensionRawToNewton(raw, zero, scale) = (raw - zero) * scale`；`TensionNewtonToX10(N)` 四舍五入夹到 `[-32767, 32767]`（非有限返回 0）。
- **`src/tunable_params.{hpp,cpp}`**：`ParamId 37..44`（`TensionLeftZero`、`TensionLeftScale`、`TensionRightZero`、`TensionRightScale`、`RubberRefF1`、`RubberRefF2`、`RubberMaxHoldSec`、`RubberAgingWarnPct`，范围与 5e 一致；43/44 `clamp_on_oob=true`）；`RuntimeParams` 8 个 `double`，补齐表/读写；`SchemaHash()` 自动变化。
- **`src/safety.hpp`**：`SafetyState` 尾部只读 `double tension_left=0, tension_right=0; bool tension_valid=false;`（注释：仅记录用，安全判断不看；`tension_valid` = 双通道 valid 且 `age_ms <= kTensionFreshMs`）。
- **`src/launch_sequence.{hpp,cpp}`**：有效位 `kShotTensionPreValid=1<<0`、`LockValid=1<<1`、`UnlockValid=1<<2`；`ShotRecord` 增 `pre_left/pre_right`、`lock_left/lock_right`、`unlock_left/unlock_right`、`tension_flags`。采样：
  1. 蓄力前：`ExpandCock()` 或从 `Released` 起步的 `ExpandLoad()` 展开时若 `latch_state==Released && tension_valid` 暂存 `pre_left_/pre_right_` 并置 `pre_valid_`；从已 `Latched` 起步装填或进入 `Probe` 清 `pre_valid_`。
  2. 锁止瞬间：`Condition::LatchCheck` 通过写 `latch_record_` 同拍拷 pre（置 PreValid 并清暂存）并写 `lock_left/right`（LockValid）；`Condition::Probe` 判 Latched 只写 lock。
  3. 解锁前：`Action::Unlock` 写 `last_shot_` 时写 `unlock_left/right`（UnlockValid）。
  4. 传感器离线不改变流程/安全判断。
- **`src/host_protocol.{hpp,cpp}`**：
  - `HostMsgType::TelemetryTension = 0x13`。
  - `TelemetryEventPayload` 尾部追加 **18 B**（总 **68 B**，前 50 B 不变）：offset 50..51 `shot_pre_l_x10` i16、52..53 `shot_pre_r_x10`、54..55 `shot_lock_l_x10`、56..57 `shot_lock_r_x10`、58..59 `shot_unlock_l_x10`、60..61 `shot_unlock_r_x10`、62..63 `shot_wait_x10` u16（0.1 s 饱和 65535）、64..65 `shot_bottom_x10` i16（0.1 mm）、66 `shot_source` u8（`LatchSource` 0=None/1=Press/2=Probe）、67 `shot_tension_flags` u8（bit0/1/2）。
  - 新增 `TelemetryTensionPayload` + `EncodeTelemetryTension`，**46 B** 固定小端：

    | 偏移 | 字段 | 类型 | 说明 |
    |---:|---|---|---|
    | 0..3 | `board_ms` | uint32 | C 板开机单调毫秒 |
    | 4 | `active_baud_code` | uint8 | 当前 RS485 波特率码（0..5，0xFF=未知） |
    | 5 | `flags` | uint8 | bit0=left_valid、bit1=right_valid、bit2=left_fresh、bit3=right_fresh |
    | 6..9 | `left_raw` | int32 | 左站（addr=2）原始值 |
    | 10..11 | `left_force_x10` | int16 | 左端 N×10 |
    | 12..13 | `left_age_ms` | uint16 | 左端年龄（!valid 或超限饱和 0xFFFF） |
    | 14..15 | `left_interval_ms` | uint16 | 左端相邻有效样本间隔（首次 0，饱和 0xFFFF） |
    | 16..19 | `left_samples` | uint32 | 左端累计有效采样数 |
    | 20..21 | `left_timeouts` | uint16 | 左端超时计数（饱和） |
    | 22..23 | `left_exceptions` | uint16 | 左端 Modbus 异常计数（饱和） |
    | 24..25 | `left_errors` | uint16 | 左端帧/CRC/串口错误计数（饱和） |
    | 26..29 | `right_raw` | int32 | 右站（addr=1）原始值 |
    | 30..31 | `right_force_x10` | int16 | 右端 N×10 |
    | 32..33 | `right_age_ms` | uint16 | 右端年龄 |
    | 34..35 | `right_interval_ms` | uint16 | 右端样本间隔 |
    | 36..39 | `right_samples` | uint32 | 右端累计有效采样数 |
    | 40..41 | `right_timeouts` | uint16 | 右端超时计数 |
    | 42..43 | `right_exceptions` | uint16 | 右端异常计数 |
    | 44..45 | `right_errors` | uint16 | 右端错误计数 |
- **`src/hw/tension_port.{hpp,cpp}`**：`TensionChannel` 增 `interval_ms`（PollStation 成功时 `now - received_ms`，首次 0）；`TensionSnapshot` 透出。
- **`test/host_test.cpp`**：新增 `TestFiveL()` 注册到 `main()`：8 参数范围/门控/双缓冲与 ResetAll；换算与溢出/NaN；左右三点采样（正常发射、Probe 无 pre、连发半程不串用 pre、传感器离线不阻塞）；`EncodeTelemetryEvent` 68 B 精确布局与 50 B 兼容；`EncodeTelemetryTension` 46 B 精确布局；`TelemetryFast` 仍 103 B、`TelemetryVision` 仍 26 B。

### 阶段 2：固件适配层

- **`src/hw/host_port.{hpp,cpp}`**：`ParamList` 的 `cur_vals` 由 48 扩 64；`PublishSnapshot` 增加 `const TelemetryTensionPayload &tension`（随 `snapshot_mutex_` 原子更新）；`session_active_` 时发 `TelemetryTension 0x13`：`left_samples` 或 `right_samples` 有变化且距上次 ≥50 ms（最高 20 Hz）时发；无新样本每 500 ms（2 Hz）保底心跳；栈保持 2048 B。
- **`src/hw/launcher_hw.{hpp,cpp}`**：`RefreshState()` 用 `active_params_` 零点/斜率算 `state_.tension_left/right` 与 `tension_valid`（双端 valid 且 age ≤250 ms）；`PublishHostSnapshot()` 用 `active_params_` 替换硬编码换算填 `TelemetryFast`（仍 103 B）、填 `TelemetryEvent` 新 18 B、组装 `TelemetryTensionPayload`（46 B，含 `interval_ms`、`active_baud_code`、读数/计数/标志）传 `host_port_.PublishSnapshot`；`OnMonitor()` 在既有 `Dart shot` 后另起一行 `Dart shotF n=%u pre=%s lk=%s ul=%sN\r\n`（各点按有效位格式化为左右值，无效 `-/-`，严格 <80 B，无空 `%s`）。
- **`README.md`**：补 8 项皮筋参数、`TelemetryTension 0x13` 46 B 字段表、`TelemetryEvent` 68 B、`Dart shotF` 行说明。

### 阶段 3：DartStudio 协议与科研档案后端

- **`tools/dart_studio/protocol.py`**：`MsgType.TELEMETRY_TENSION = 0x13`；`TelemetryEvent` 增带默认值 10 字段（`shot_pre_l_n, shot_pre_r_n, shot_lock_l_n, shot_lock_r_n, shot_unlock_l_n, shot_unlock_r_n, shot_wait_s, shot_bottom_mm, shot_source, shot_tension_flags`），`decode_telemetry_event()` 兼容 50/68 B（68 B 尾部 `<hhhhhhHhBB`）；新增 `TelemetryTension` dataclass + `decode_telemetry_tension(payload)`（严格 46 B，格式按上表；短包抛 `ValueError`），属性 `left_valid/right_valid/left_fresh/right_fresh` 与派生 `mean_force_n/diff_force_n/scalar_sum_n`。
- **新增 `tools/dart_studio/rubber_archive.py`**（存储目录 `tools/dart_studio/rubber_archive/`，惰性创建、追加写、`ReplayTransport` 回放 **严格只内存不写盘**）：
  - `archive_state.json`：`set_id`（默认 `SET-UNASSIGNED` 并提示）、`session_id`（`SES-YYYYMMDD-NNN`）、递增 `global_cycle_id`、各套 `cycle_count`、`calibration_id` 当前值。
  - 表结构见 §2.5（sets/sessions/calibrations/param_changes/cycles/traces/quality_reports）。
  - 标定版本：收到 `PARAM_INFO` 初始快照或 `PARAM_ACK` 成功改 `ParamId 37..40` → 比对最新版本，数值变则生成新 `CAL-YYYYMMDD-NNN` 写 `calibrations.jsonl`；每次连接核对当前零点/斜率与上次是否一致，不一致提示“标定系数与上次不同”。
  - 循环计数：`TelemetryFast.latch_state` 3 帧防抖：`2→1` 开循环（锁当前 set/session/calibration）；`0→1`（重启探测已有锁止）开 `resume_incomplete`、`counted=false`（不自动增号，可手动补记）；离开 1 同 3 帧防抖后封口：±2 s 内 `shot_number` 递增 → `shot`，未见递增且回停靠/退膛步骤 → `decock`（可标 `test_cock`），活跃循环中串口断 → `disconnect_incomplete`；封口时 `counted` 循环**无条件**递增 `global_cycle_id` 与该套 `cycle_count` 并写 `cycles.jsonl`（无效也不跳过），`!(left_valid&&right_valid)`、保压期有效点 <80%、通道错误暴增、`SET-UNASSIGNED` 等置 `data_valid=false` 并填 `invalid_reasons`（`left_offline/right_stale/missing_pre_point/unregistered_set/offline_manual_entry` 等）。WS 指令 `rubber_record_manual_cycle` 支持离线/未锁止测试上膛手动补录 1~N 次（`manual_offline`/`test_cock`，`data_valid=false`）。
  - `traces/<session_id>.jsonl`：保压段（3 帧防抖进入 1 起）5 Hz 抽样 + 离开锁止后 10 s 恢复尾迹 5 Hz，每点含 §2.5 所列字段；同时派生保压时长、松弛量（N）、松弛速率（N/min）供 cycles 记录。
  - 数据质量：对所有收到的 0x13 帧按通道内存聚合：`n_frames`、`n_new_samples`（samples 递增次数）、`n_duplicate`、`n_valid`（valid&&age≤250）、`n_missing`（!valid）、`n_stale`（valid&&age>250）及占比；**实际采样间隔用帧内 `interval_ms`** 统计 mean/median/std/P95/P99/max + 分箱直方图（`<20,20-50,50-100,100-150,150-250,250-500,≥500 ms`；对 0 和首次跳过）；`age_ms`（仅 valid）median/P95/max；`timeouts_delta/exceptions_delta/errors_delta`；`calibration_complete`；论文四级样本量 `n_sets/n_sessions/n_cycles_total/valid/invalid/n_trace_timepoints/n_channel_observations(=2×时间点，配对非独立)`；场次封口与每 60 s 刷 `quality_reports/<session_id>_quality.json`。
  - 导出：CSV（UTF-8 BOM）`kind=sets|sessions|calibrations|cycles|traces|quality|param_changes`（可 `set_id/session_id` 过滤）与 `kind=bundle` ZIP（全部 CSV+原始 JSONL+`manifest.json` 含四级样本量/术语说明/数据字典）。
  - 统计摘要：循环衰减趋势（F1/lock/unlock 对 `cycle_count` 与 `elapsed_days`、相对首轮/相对 F2 衰减 %）、保压超时预警（`kRubberMaxHoldSec`）、老化预警（`kRubberAgingWarnPct`）、左右差值统计；按套/场次/循环分层；阶段 B 建议力 `F_target=(F+F2)/2` 标“工程调参参考，非科研结论”。
- **`tools/dart_studio/server.py`**：`StudioEngine` 集成 `RubberArchive`，真实串口/桥接连接自动开场、断开/手动结束封口（`ReplayTransport` `replay_mode=True`）；`_dispatch_studio` 喂 `HELLO_ACK/TELEMETRY_FAST/TELEMETRY_EVENT/TELEMETRY_TENSION/PARAM_INFO/PARAM_ACK` 并广播 `telemetry_tension`、增量 `rubber_update`；`_close_transport()` 封口；WS 指令 `rubber_get_state`、`rubber_register_set`、`rubber_switch_set`、`rubber_update_session_meta`、`rubber_create_calibration`、`rubber_record_manual_cycle`、`rubber_get_quality`；HTTP `/api/rubber/export?kind=...&set_id=...&session_id=...`；录包/回放支持新帧。

### 阶段 4：DartStudio 前端与单测

- **`web/index.html`（+少量 `style.css`）**：
  - 在线调参 `classifyParamGroup`/`groupOrder` 新增 `"Tension / 皮筋"` 分组（8 项自动成组、导出 Diff）。
  - 右侧新增「皮筋档案」标签页：
    - 试样与场次条：当前 `set_id`、`session_id`、套 `cycle_count`、`global_cycle_id`、`calibration_id`；「登记/换套」「编辑场次备注（操作人/房间环境）」「手动补录离线循环」「空载归零（采当前 raw 写左右零点，二次确认走标准 PARAM_SET）」「新建标定」按钮；每次新场次醒目提示当前生效 `set_id`，提供“确认沿用/更换新套”。
    - 实时卡：左端观测力、右端观测力（各含 N/raw/age/valid）、双端均值、双端差值（L−R）、双端标量和、当前保压时长（超上限高亮）、通道错误计数；F1/lock/unlock 双端显示；阶段 B 建议力（带“工程调参参考”标注）。
    - 图表：Canvas 2D 保压+10 s 恢复松弛曲线（左/右/均值叠加）；纵向趋势（X 轴 `elapsed_days` 或 `cycle_count`）；左右差值随循环；采样间隔直方图；age 分布；当前场次质量表与四级样本量卡片；最近循环表（四编号、`data_valid` 标签、`cycle_type`）。
    - 边界声明条：仅宏观观测记录与统计；同一套左右两端配对测力非独立样本；不参与发射/安全控制。
    - 导出：单表 CSV + ZIP 研究档案包。
- **测试**：新增 `test_rubber_archive.py`（四编号与换套重置 `cycle_count`、3 帧防抖、shot/decock/disconnect/test_cock/manual_offline、`resume_incomplete` 不加号、无效循环仍递增且标 `data_valid=false`、`known_pre_cycles` null、标定变更派生 `calibration_id`、采样间隔/age/错误/缺失/重复质量表、四级样本量、CSV/ZIP 导出 UTF-8 BOM、回放零写盘隔离）；`test_protocol.py` 增 0x13 46 B 编解码/短包拒绝与 50/68 B `0x11` 兼容；`test_sessions.py` 验证 `StudioEngine` 分发与 5k `0x12` 兼容。

---

## 5. 阶段划分与文件清单

| 阶段 | 文件 | 改动内容 |
|---|---|---|
| 1 固件纯逻辑 | `src/dart_params.hpp`、`src/tunable_params.{hpp,cpp}`、`src/safety.hpp`、`src/launch_sequence.{hpp,cpp}`、`src/host_protocol.{hpp,cpp}`、`src/hw/tension_port.{hpp,cpp}`、`test/host_test.cpp` | 8 参数与换算；`SafetyState` 张力只读字段；`ShotRecord` 左右三点快照；`TelemetryEvent` 68 B；`TelemetryTension 0x13` 46 B；`interval_ms`；`TestFiveL()` |
| 2 固件适配层 | `src/hw/host_port.{hpp,cpp}`、`src/hw/launcher_hw.{hpp,cpp}`、`README.md` | `ParamList` 64；0x13 发送节流（20 Hz/2 Hz 心跳）；力值换算用在线参数；填 Event 68 B / Tension 46 B；`Dart shotF` 行；README |
| 3 上位机后端 | `tools/dart_studio/protocol.py`、新增 `rubber_archive.py`、`server.py` | 解码 0x13/68 B；`RubberArchive` 四编号/档案/档案状态/循环计数/轨迹/质量/标定/导出；WS 指令与 HTTP 导出 |
| 4 前端与单测 | `tools/dart_studio/web/index.html`、`web/style.css`、新增 `test_rubber_archive.py`、改 `test_protocol.py`/`test_sessions.py` | 「皮筋档案」页、Tension 参数组、空载归零、质量表/图、CSV/ZIP 导出；全部单测 |
| 5 验证 | 见 §6 | 主机测试、纯逻辑检查、固件构建、DartStudio 单测、JS `node --check`、台架/实车验收 |

**5e 处置**：5l 实施完成后，5e 定稿标记「由 5l 取代」，不再单独实施 5e。

---

## 6. 验收标准与验证命令

> 严禁运行 `xrobot setup --update`；Windows 构建强制 `-j 1`，因 `sizeof(RuntimeParams)/ShotRecord/HostPort/DartLauncher` 增大，**必须核对 `app_main.cpp.obj` 同步重编**（必要时删该 obj 触发）。

1. **主机测试 + HX711 + 纯逻辑检查**：
   ```powershell
   $env:PATH = "C:\Users\Lenovo\AppData\Local\Programs\Webots\msys64\mingw64\bin;" + $env:PATH
   Set-Location C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher
   $src = (Get-ChildItem src\*.cpp).FullName
   g++ -std=c++17 -Wall -Wextra -Werror -O1 -Isrc test\host_test.cpp $src -o build-host\host_test.exe
   if ($?) { .\build-host\host_test.exe }
   g++ -std=c++17 -Wall -Wextra -Werror -O1 -Isrc -Isrc\hw -Itest\hx711_stubs test\hx711_port_test.cpp src\hw\hx711_port.cpp -o build-host\hx711_port_test.exe
   if ($?) { .\build-host\hx711_port_test.exe }
   Select-String -Path src\*.hpp, src\*.cpp -Pattern '#include\s*[<"](libxr|stm32|cmsis|FreeRTOS|main\.h)|#define'
   ```
   标准：`host_test.exe`（含 `TestFiveL()` 及既有全部断言）与 `hx711_port_test.exe` PASS；纯逻辑依赖检查零输出。
2. **固件构建**：
   ```powershell
   Set-Location C:\Users\Lenovo\Desktop\xrobot\dart-fw
   cmake --build --preset debug -j 1
   if ($?) { Get-FileHash build\debug\DevC.elf -Algorithm SHA256 }
   ```
   标准：零错零新警告；构建输出含 `app_main.cpp.obj`、`tunable_params.cpp.obj`、`launch_sequence.cpp.obj`、`host_protocol.cpp.obj`、`host_port.cpp.obj`、`launcher_hw.cpp.obj`、`tension_port.cpp.obj` 重编；记录 ELF SHA-256 与 RAM/FLASH。
3. **DartStudio 单测 + JS 检查 + 禁改文件核查**：
   ```powershell
   Set-Location C:\Users\Lenovo\Desktop\xrobot
   .\.venv\Scripts\python.exe -m unittest discover -s tools\dart_studio -p "test_*.py" -v
   node --check tools\dart_studio\web\scope.js
   .\.venv\Scripts\python.exe -c "import re, pathlib, subprocess, tempfile; html = pathlib.Path('tools/dart_studio/web/index.html').read_text(encoding='utf-8'); js = re.findall(r'<script>([\s\S]*?)</script>', html)[-1]; p = pathlib.Path(tempfile.gettempdir()) / 'dart_studio_inline_check.js'; p.write_text(js, encoding='utf-8'); subprocess.run(['node', '--check', str(p)], check=True)"
   ```
   标准：`test_protocol.py`、`test_rubber_archive.py`、`test_sessions.py`、`test_twin.py` 全绿；`scope.js`/内联 JS `node --check` 通过；确认 `twin.py`、`src/vision_frame.*` 未被改动。
4. **台架/实车验收（待烧录后）**：
   - 「在线调参」出现「Tension / 皮筋」8 项；空载归零或改斜率后实时力值变化、`calibrations.jsonl` 生成新 `calibration_id`、`导出 Diff` 可回填；重启后若系数与上次不同会提示。
   - 登记 `SET-001` 并建场次；完成 1 次上膛→保压 15 s→发射与 1 次上膛→保压 10 s→退膛：核对 `cycles.jsonl` 记录 `cycle_count=1,2`、`cycle_type=shot, decock`、左右三点观测力完整、`traces/<session_id>.jsonl` 含保压与 10 s 恢复尾迹；`resume_incomplete`（重启探测）不增加计数；离线/未锁止测试可手动补录（`data_valid=false`）。
   - 拔掉一路 RS485 传感器线再做 1 次退膛：流程不阻塞不报安全故障，`cycle_count` 照常 +1，该条 `data_valid=false` 且 `invalid_reasons` 标出离线通道；接线恢复后下一循环编号连续。
   - 场次结束生成 `quality_reports/<session_id>_quality.json`；核对左右通道 `n_new_samples`/有效/缺失/陈旧/重复、采样间隔分位与直方图（用 `interval_ms`）、age 分布、错误增量、四级样本量；ZIP 导出在 Excel/Python 中无乱码、无“合力”误用、未知字段不填 0。
   - 5k 兼容：小电脑 `bridge_agent.py --vision-pty` + 视觉节点 + DartStudio 同时运行，0x12 与 0x13/0x11 并发无丢帧、CRC 错误不飙升；全程不影响上膛/退膛/发射/安全保持。

---

## 7. 风险点与需人工确认处

| 编号 | 风险 / 待确认 | 处置 |
|---:|---|---|
| R1 | 落盘量与频率（半年 ≤1000 循环） | `cycles.jsonl` 每循环 1 行（<1 MB）；`traces/<session_id>.jsonl` 仅保压 + 10 s 恢复期 5 Hz（每循环约 200 点，1000 循环约 20~40 MB）；质量统计内存增量聚合、每 60 s/封口刷 JSON；需要 50 Hz 全速原始流时用现有手动「录包」 |
| R2 | 小电脑时间基准（无 RTC 电池/断网） | 开新场次检测墙上时钟早于历史或早于 2026-01-01 → `clock_suspect=true` 并在 UI 告警；`global_cycle_id`/`board_ms` 单调不受影响；建议确认小电脑是否有 RTC/校时习惯 |
| R3 | 忘记换套 | 新场次 UI 醒目展示当前 `set_id` 与上次使用，提示“确认沿用/更换新套”；支持事后在 `sets/sessions` 记身份勘误审计（不篡改原始记录）；`SET-001` 首套由实车首日登记（或预置模板）待用户选定 |
| R4 | 标定 RAM 默认值重启跳变 | 收到 `PARAM_INFO` 自动与上次 `calibration_id` 比对，不一致即新建版本并提示；原始 raw 完整留存可重算 N；提醒用户 `导出 Diff` 回填 `dart_params.hpp` |
| R5 | 循环边界（未锁止测试/离线发射/重启） | 3 帧防抖自动捕获进入锁止的发射/退膛；未锁止测试/离线循环用「手动补录循环」(`data_valid=false`)；`0→1` 重启探测记 `resume_incomplete` 不自动 +1；不强制固件开机级 `cock_attempts` 计数 |
| R6 | 串口带宽与 5k 兼容 | 0x13 帧在线 6+46+2=54 B ×20 Hz ≈1.1 KB/s（2 Hz 心跳另计）；0x11 仅 1 Hz/新发时（+18 B/s）；50 Hz TelemetryFast 约 5.6 KB/s；0x12 约 0.7 KB/s；合计 <7.5 KB/s，低于 115200 串口约 11.5 KB/s 与 USB CDC FS 能力；不改 0x12/0xA5/bridge 复接 |
| R7 | `sizeof(DartLauncher)` 增大增量构建踩内存（5c 历史教训） | 强制 `-j 1` 构建并在日志核对 `app_main.cpp.obj` 重编 |
| R8 | 需人工确认（无安全影响，默认按本定稿） | `set_id` 默认 `SET-001…`、`session_id` `SES-YYYYMMDD-NNN`、`calibration_id` `CAL-YYYYMMDD-NNN`；`SET-UNASSIGNED` 未登记提示；`known_pre_cycles` 未知填 null；`traces` 5 Hz 策略；0x13 46 B（含 interval_ms）；`resume_incomplete` 不自动 +1 |
| R9 | 结论边界与术语 | 仅宏观观测；术语左/右端观测力、双端均值/差值（L−R）/标量和，禁用“合力”“传递损耗”误称；阶段 B 建议力标“工程调参参考，非科研结论”；不改控制/安全 |

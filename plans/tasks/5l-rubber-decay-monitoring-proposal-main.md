# 任务 5l A 版方案（主对话）：皮筋衰减监测与科研数据档案

- **日期**：2026-12-15
- **任务号**：5l
- **对应事项**：Orca item 29
- **作者**：主对话（A 版）
- **定位**：单独的皮筋衰减计划；把 5e 未实施的皮筋监测定稿与本次确定的科研数据口径合并落地（固件只读采集 + DartStudio 日志/档案/分析），不改控制/安全、不含串口协议大改（那是另行任务）。

---

## 一、背景与已定口径

1. **研究定位**：多套皮筋、小样本、非平衡、不等间隔的纵向观测研究；周期约半年，所有套合计最多约 1000 次循环；独立试样单元 = **套**（一套 = 同时装机的一组皮筋，左右两端各接一个传感器，整套使用/整套更换，不拆分、不跨套共用）；一套皮筋的数据**只有两端传感器拉力**，没有长度/应变/温度等；实验时间完全不固定。
2. **统计层级**：套（独立单元）→ 场次（重复观测）→ 循环（重复观测，可能序列相关）→ 循环内左右通道与连续采样点（配对、时间相关）。论文分别报告：套数、循环数、连续时间点数、双通道观测值数，不能互相替代。
3. **循环定义**：一次完整拉伸与卸载 = 1 次循环；实际发生的循环均计入（发射、退膛、测试上膛都算；数据无效也照样计入），不能因为一条数据无效就把后续循环编号前移。`cycle_count` 挂在套上，`global_cycle_id` 全课题递增。
4. **四个编号 + 档案（全部由上位机日志层维护）**：
   - `set_id`（套）、`session_id`（场次）、`global_cycle_id`（全局循环）、`cycle_count`（套内累计循环）；
   - `sets` 档案：登记时间、首次使用日期、历史是否已知、已知登记前循环次数、批次、材料来源、存放备注等（未知填未知，不填 0）；
   - 溯源：固件/协议版本、标定版本 `calibration_id`、参数变更记录、操作人、环境/场次备注；
   - 观测：原始双通道 raw 与换算 N、时间戳、age、有效位、通道身份、通信错误计数；原始值必须完整保留，均值/差值只是派生列。
5. **术语**：左端观测力、右端观测力、**双端均值**、**双端差值**、**双端标量和**；不把标量和称作“合力”，差值也不能直接解释为传递损耗；原始双通道数据完整保留。
6. **结论边界**：只做宏观观测的现象描述、统计关联、重复性/时间相关性、测量不确定性；不直接认定分子链断裂等化学机理，不做材料本构参数反演。
7. **安全边界**：拉力数据只用于记录、统计、展示、提示，绝不接入发射/安全控制闭环（不改 `FireBlocker`/`Safety`/`LaunchSequence` 的跳转条件）。
8. **现有代码基础**（均基于当前未提交的 5d..5k 工作副本）：
   - 固件 `tension_port.{hpp,cpp}` 已轮询双站 Modbus（左 addr=2、右 addr=1），`TensionSnapshot` 已有 left/right 的 `raw/samples/timeouts/exceptions/errors/age_ms/valid`；`host_protocol` 的 `TelemetryFast`（103 B）尾部已有 `rs485_l_raw/rs485_r_raw/rs485_l_force_x10/rs485_r_force_x10`，但换算仍是硬编码 `(raw+5)*20.6`、`(raw+4)*20.6`，没有把采样时间戳/age/有效位/错误计数/采样计数单独传给上位机；`TelemetryEvent` 目前 50 B；5e 定稿（`plans/tasks/5e-rubber-stability-monitoring-final.md`，已规划未实施）已规划 8 项在线调参（ParamId 37..44）、`ShotRecord` 三点拉力快照、`TelemetryEvent` 50→62 B、`rubber_monitor.py` 自动落盘与「皮筋分析」页。
   - DartStudio：`protocol.py` 有 `HostFrameParser`、`TelemetryFast/Event` 解码；`server.py` 有 WS 广播/录包/回放；`web/index.html` 有实时遥测/在线调参/示波器；尚无皮筋日志/档案/质量分析模块。
   - 5k 已新增 `TelemetryVision = 0x12`（26 B）并保持 `TelemetryFast` 103 B / `TelemetryEvent` 50 B 长度不变；本任务在 `TelemetryEvent` 尾部扩展（兼容旧 50 B 录包），并新增独立张力质量消息，不动 0x12。

---

## 二、A 版设计

### 阶段 1：固件纯逻辑——张力标定换算、参数与三点快照（按 5e 基础 + 本次口径）

- **`src/dart_params.hpp` / `src/tension_modbus.{hpp,cpp}`**：
  - 常量：`kTensionLeftZero=-5.0`、`kTensionLeftScale=2.06`、`kTensionRightZero=-4.0`、`kTensionRightScale=2.06`、`kRubberRefF1=0.0`、`kRubberRefF2=0.0`、`kRubberMaxHoldSec=30.0`、`kRubberAgingWarnPct=10.0`。
  - `TensionRawToNewton(raw, zero, scale) = (raw - zero) * scale`；`TensionNewtonToX10(N)` 乘 10 四舍五入并夹到 `int16` 范围。
- **`src/tunable_params.{hpp,cpp}`**：按 5e 增加 `ParamId 37..44`（左右零点/斜率、`RubberRefF1/F2`、`RubberMaxHoldSec`、`RubberAgingWarnPct`）及 `RuntimeParams` 字段和读写；`host_port.cpp` 的 `ParamList` 缓冲 `cur_vals` 由 48 扩到 64。
- **`src/safety.hpp`**：`SafetyState` 增加只读 `tension_left`、`tension_right`、`tension_valid`（两条通道都有样本且 `age_ms <= 250`；仅记录用，安全判断不看）。
- **`src/launch_sequence.{hpp,cpp}`**：按 5e 给 `ShotRecord` 增加 `pre_tension`（蓄力前 F1）、`lock_tension`（锁止瞬间 F2）、`unlock_tension`（解锁前 F）与 `tension_flags`（bit0/1/2 有效位）。采样规则：
  - 蓄力前 F1：`ExpandCock()`（及从 Released 起步的 `ExpandLoad()`）展开时若 `latch_state==Released && tension_valid` 记录 `tension_left+tension_right`（双端标量和）并置有效；
  - 锁止瞬间：`Condition::LatchCheck` 通过写 `latch_record_` 同拍写 `lock_tension` 及有效位（`Probe` 判已锁住只写 lock）；
  - 解锁前：`Action::Unlock` 开锁拷贝 `latch_record_` 到 `last_shot_` 时写 `unlock_tension` 及有效位；
  - 从已 `Latched` 起步装填或 `Probe` 判锁住时显式置 F1 无效；传感器离线不阻塞流程、不影响安全。

### 阶段 2：固件协议与适配层——遥测扩展 + 独立张力质量消息

- **`src/host_protocol.{hpp,cpp}`**：
  1. `TelemetryEventPayload` 尾部追加 12 B（总 62 B，兼容旧 50 B）：`shot_f1_x10`、`shot_lock_x10`、`shot_unlock_x10`（int16）、`shot_wait_x10`（uint16）、`shot_bottom_x10`（int16）、`shot_source`（uint8）、`shot_tension_flags`（uint8）。
  2. 新增 `HostMsgType::TelemetryTension = 0x14`（**40 B**，固定小端），把双端采样质量随帧带上来：

     | 偏移 | 字段 | 类型 | 说明 |
     |---:|---|---|---|
     | 0..3 | `board_ms` | uint32 | C 板时间 |
     | 4 | `flags` | uint8 | bit0=left_valid、bit1=right_valid、bit2=both_valid_recent(age≤250ms) |
     | 5..8 | `left_raw` | int32 | 左端原始值 |
     | 9..12 | `right_raw` | int32 | 右端原始值 |
     | 13..14 | `left_force_x10` | int16 | 左端换算 N×10 |
     | 15..16 | `right_force_x10` | int16 | 右端换算 N×10 |
     | 17..18 | `left_age_ms` | uint16 | 左端样本年龄（饱和 0xFFFF） |
     | 19..20 | `right_age_ms` | uint16 | 右端样本年龄 |
     | 21..22 | `left_samples` | uint16 | 左端有效样本计数低16位 |
     | 23..24 | `right_samples` | uint16 | 右端有效样本计数低16位 |
     | 25..26 | `left_errors` | uint16 | 左端错误计数低16位 |
     | 27..28 | `right_errors` | uint16 | 右端错误计数低16位 |
     | 29..30 | `left_timeouts` | uint16 | 左端超时计数 |
     | 31..32 | `right_timeouts` | uint16 | 右端超时计数 |
     | 33..34 | `left_exceptions` | uint16 | 左端异常计数 |
     | 35..36 | `right_exceptions` | uint16 | 右端异常计数 |
     | 37 | `calibration_id` | uint8 | 当前皮筋标定版本（8 项参数变更时递增） |
     | 38..39 | `reserved` | uint16 | 置 0 |
  3. 新增 `EncodeTelemetryTension` 编码函数。
  4. 不改 `TelemetryFast` 103 B 已有字段布局（只把 `rs485_l/r_force_x10` 的换算改为使用在线标定系数）。
- **`src/hw/host_port.{hpp,cpp}`**：
  - `TelemetryTension` 在 `session_active_` 时按 `telem_hz_` 同节奏（上限 50 Hz）发送；发送周期跟随 `TelemetryFast`（如 50 Hz 设置时每拍发一条 40 B，带宽约 2 KB/s，USB CDC 无压力）。
  - 新增 `CurrentParams()`/标定快照读取，供 `LauncherHardware` 使用。
- **`src/hw/launcher_hw.{hpp,cpp}`**：
  - `State()` 填 `tension_left/right/valid`（用 `tension_rs485_.Read()` 的左右通道，`valid && age_ms <= 250`）；
  - `PublishHostSnapshot()`：用 `active_params_` 的零/斜率算 `fast.rs485_l/r_force_x10`；填 `TelemetryEvent` 新增 12 B；填 `TelemetryTension`（采样质量、计数、标定版本 `calibration_id`）；
  - `OnMonitor()` 的 `Dart shot` 行尾追加 `f1=%.1f lock=%.1f f=%.1fN`（按有效位无效打 `-`，整行 ≤115 B）；
  - 不改 `Tick()` 控制逻辑、`Safety`、`LaunchSequence` 条件与执行器输出；`README.md` 同步。
- **`test/host_test.cpp`**：新增 `TestFiveL()`：8 项调参范围与写入门控、`TensionRawToNewton`/`TensionNewtonToX10` 边界、三点快照采样（正常上膛发射、Probe 路径、连发半程不串用 F1、传感器离线不阻塞）、62 B `TelemetryEvent` 兼容解码、40 B `TelemetryTension` 编解码、`TelemetryFast` 仍 103 B。

### 阶段 3：DartStudio 日志/档案层（科研数据核心）

- **新增 `tools/dart_studio/rubber_monitor.py`**（`RubberMonitor`，Replay 模式只读不写）：
  - 落盘目录 `tools/dart_studio/rubber_logs/`，惰性创建：
    - `sets.jsonl`：套档案（`set_id`、`registration_time`、`first_use_date`、`history_known`、`prior_cycle_count`、`batch_id`、`material_source`、`storage_note`、`remark`、`current` 标记）；支持新增/切换当前套（换套即整套更换，session 随之绑定新 set）。
    - `sessions.jsonl`：`session_id`（自动生成 `YYYYMMDD_HHMMSS` 或递增，避免跨日混淆）、`set_id`、开始/结束时间（电脑墙上时钟）、操作人、房间/环境备注、firmware_version、protocol_version、remark。
    - `samples.jsonl`（或按 session 分文件 CSV）：连续原始观测，接收自 `TelemetryTension`：电脑墙上时间、`board_ms`、session_id、set_id、当前 global_cycle_id/cycle_count、左右 raw、左右 N、左右 valid/age_ms、samples/errors/timeouts/exceptions、本次接收与上次间隔；**原始双通道值完整保留**，均值/差值/标量和只作派生列。
    - `cycles.jsonl`（逐循环/逐发）：`global_cycle_id`、`set_id`、`session_id`、`cycle_count`（套内累计，从 1 开始）、`event_type`（`fire`/`decock`/`test`/`unknown`）、打开/闭合时间、`shot_number`、F1/lock/unlock/wait/bottom/source/tension_flags、`calibration_id`、预紧丝杠位置 `pitch_mm`、双端均值/差值/标量和、松弛量/速率（从对应 hold 曲线派生）；无效循环也保留记录（flags 标明），不跳过编号。
    - `holds.jsonl`：`latch_state` 连续 3 帧防抖进入 1（已锁住）后按 5 Hz 抽样记录保压松弛曲线，离开 1 后记录 10 s 恢复尾迹，封口标注结束原因（`shot`/`decock`/`disconnect`）、保压时长、松弛量（N）、松弛速率（N/min）。
    - `calibration.jsonl` / `param_changes.jsonl`：ParamInfo 初始快照、每次 ParamAck（OK/CLAMPED）的调参记录（参数号、旧值、新值、墙上时间、C 板时间、调参后 `calibration_id`）；`calibration_id` 由 8 项皮筋标定参数的版本计数或哈希生成，每条 samples/cycles/holds 记录都带当前 `calibration_id`。
  - **循环计数规则**：`latch_state` 经 3 帧防抖进入 1（已锁住）时开启一个新循环：`global_cycle_id` 全局 +1、`cycle_count` 该套 +1，记 `event_type` 先 `pending`；离开 1（2=已放开）时闭合：若 `shot_number` 增加判 `fire`，否则 `decock`，连接中断封口 `disconnect`；支持手动补记/校正循环（记录 `manual` 来源，用于数据丢失等场景，不丢号）。上膛失败/探测判已锁住等所有进入已锁住的拉伸都算。
  - 统计摘要：循环衰减趋势（首轮/相对 F2 衰减 %、F1/F/lock 趋势斜率）、保压超时预警（`kRubberMaxHoldSec`）、`kRubberAgingWarnPct` 老化预警、左右差值统计、按套/场次/单循环分层汇总。
  - 数据质量：每场次/通道统计：总接收数、有效数、有效率、缺失/陈旧数、`age` 中位数/P95、采样间隔 mean/median/std/P95/P99/max（秒）、实际频率 Hz、error/timeout/exception 计数、重复/跳号检查；生成直方图数据。导出功能生成 UTF-8 BOM CSV：`sets/sessions/observations/cycles/holds/calibration/quality`（列名对应商定档案字段）。
  - 只记录、不把拉力接入任何控制/安全判断；不修改 `twin.py`。
- **`tools/dart_studio/protocol.py`**：新增 `TELEMETRY_TENSION = 0x14`、`TelemetryTension` dataclass + `decode_telemetry_tension(payload)`（40 B，短包兼容）；`TelemetryEvent` 增加带默认值的 7 个字段，`decode_telemetry_event` 兼容 50 B/62 B；新增 `TELEMETRY_TENSION` 帧测试向量与 62 B event 测试。
- **`tools/dart_studio/server.py`**：
  - `_dispatch_studio` 接入 `TELEMETRY_TENSION` 广播 `telemetry_tension`（含推导的均值/差值/标量和便于前端显示，但原始值同帧保留）并喂给 `RubberMonitor`；`TelemetryFast/Event/ParamInfo/ParamAck` 同步喂入；`_close_transport()` 封口 session/current cycle。
  - WS 指令：`rubber_get_state`（当前 set/session/cycle/calibration/质量摘要）、`rubber_add_set` / `rubber_set_current` / `rubber_update_set`、`rubber_set_session_meta`（operator/room/environment/note）、`rubber_set_auto_log`、`rubber_manual_cycle`（手动补记）、`rubber_load_history`。
  - HTTP `/api/rubber/export?kind=sets|sessions|observations|cycles|holds|calibration|quality`（UTF-8 BOM CSV）。
  - 录包机制兼容新增帧；回放模式不写盘、只内存统计。

### 阶段 4：DartStudio 前端（「皮筋衰减」标签页）

- `web/index.html`（+少量 `style.css`）：
  - 顶部/卡片：当前套选择与「登记新套/换套」、场次信息（自动 session_id、操作人/环境备注输入）、自动记录状态与日志路径、`cycle_count` / `global_cycle_id`、`calibration_id`。
  - 实时数值卡：**左端观测力、右端观测力、双端均值、双端差值、双端标量和**（N）、左右 age/有效期状态、当前保压时长（超 `kRubberMaxHoldSec` 高亮）、当前阶段 B 建议力 `F_target=(F+F2)/2`、老化预警（`kRubberAgingWarnPct`）、三点快照 F1/F2/F。
  - 图表：保压松弛多轮叠加曲线；循环衰减趋势（F1/F/lock 对循环序号与对 `elapsed_days` 两种 X 轴）；左右差值随循环变化；采样间隔分布直方图；age 分布；每套/每场次数据质量表与实验日历。
  - 在线调参新增「Tension / 皮筋」分组（8 项参数），含「空载归零」快捷按钮（采当前 raw 写左右零点，二次确认走标准 ParamSet 门控）；参数变更即时进 `calibration.jsonl`。
  - 导出按钮：各表 CSV；术语严格用“左端观测力/右端观测力/双端均值/双端差值/双端标量和”，不出现“合力”。
- 测试：`tools/dart_studio/test_rubber.py`（新增：set/session/cycle 计数与防抖、无效循环保留、50/62 B 兼容、40 B tension 解码、质量统计、手动补记、回放不写盘、CSV 导出字段）以及 `test_protocol.py`/`test_sessions.py` 增补；`node --check`。

---

## 三、阶段划分与文件清单

| 阶段 | 文件 | 改动内容 |
|---|---|---|
| 1 纯逻辑 | `src/dart_params.hpp`、`src/tension_modbus.{hpp,cpp}`、`src/tunable_params.{hpp,cpp}`、`src/safety.hpp`、`src/launch_sequence.{hpp,cpp}`、`test/host_test.cpp` | 8 项在线标定/参考参数；raw→N 换算；`SafetyState` 张力只读字段；`ShotRecord` 三点快照与有效位 |
| 2 固件适配/协议 | `src/host_protocol.{hpp,cpp}`、`src/hw/host_port.{hpp,cpp}`、`src/hw/launcher_hw.{hpp,cpp}`、`README.md` | `TelemetryEvent` 50→62 B；新增 `TelemetryTension 0x14`（40 B）；`HostPort` 按遥测节拍发 0x14、ParamList 缓冲 64；`State()`/`PublishHostSnapshot()` 填张力字段；`Dart shot` 尾追 f1/lock/f；README 同步 |
| 3 日志/档案 | 新增 `tools/dart_studio/rubber_monitor.py`；改 `protocol.py`、`server.py`、`test_protocol.py`、`test_sessions.py` | 四编号、sets/sessions/cycles/holds/samples/calibration 表、数据质量统计、CSV 导出、WS 指令 |
| 4 前端 | `tools/dart_studio/web/index.html`、`web/style.css`、新增 `test_rubber.py` | 「皮筋衰减」标签页、实时卡、曲线/直方图、调参分组与空载归零、导出 |
| 5 验证 | 见下节命令 | 主机测试、纯逻辑检查、固件构建、DartStudio 单测与 JS 检查 |

不改：`TelemetryFast` 103 B 与 `TelemetryVision 0x12` 布局；`xrobot.lock`/YAML/`xrobot_main.hpp`/BSP/`twin.py`/`yaw_geometry.*`；安全与发射逻辑；不跑 `xrobot setup --update`。

---

## 四、验收标准与验证命令

1. **主机测试**（`DartLauncher`）：`host_test.exe` PASS（含 `TestFiveL()`：标定换算、8 参数门控、三点快照与有效位、Probe/连发不串用 F1、离线不阻塞、62 B 事件兼容、40 B tension 编码、TelemetryFast 仍 103 B）；`hx711_port_test.exe` PASS；纯逻辑依赖检查零输出。
   ```powershell
   $env:PATH = "C:\Users\Lenovo\AppData\Local\Programs\Webots\msys64\mingw64\bin;" + $env:PATH
   Set-Location C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher
   $src = (Get-ChildItem src\*.cpp).FullName
   g++ -std=c++17 -Wall -Wextra -Werror -O1 -Isrc test\host_test.cpp $src -o build-host\host_test.exe
   if ($?) { .\build-host\host_test.exe }
   Select-String -Path src\*.hpp, src\*.cpp -Pattern '#include\s*[<"](libxr|stm32|cmsis|FreeRTOS|main\.h)|#define'
   ```
2. **固件构建**：`cmake --build --preset debug -j 1` 零错零新增警告，确认 `app_main.cpp.obj`（`sizeof(DartLauncher)` 变化）、`host_protocol.cpp.obj`、`host_port.cpp.obj`、`launcher_hw.cpp.obj`、`launch_sequence.cpp.obj` 等重编；记录新 `DevC.elf` SHA-256 与 RAM/FLASH。
3. **DartStudio**：`.\.venv\Scripts\python.exe -m unittest discover -s tools\dart_studio -p "test_*.py" -v` 全 PASS（含新增 `test_rubber.py`）；`scope.js` 与 `index.html` 内联脚本 `node --check` 通过。
4. **台架/实车验收（待烧录后）**：
   - 在 DartStudio「皮筋衰减」页登记一套 `set_id` 与场次，自动记录开启；
   - 做一次上膛→保压→发射（或退膛），确认 `cycles.jsonl` 的 `cycle_count`、`global_cycle_id`、F1/lock/unlock/wait、`calibration_id`、`pitch_mm` 齐全；无效数据的那次循环号仍保留；
   - 采 `samples.jsonl`、`holds.jsonl` 并导出各 CSV，检查左右原始值/N、age、有效位、通信错误计数与质量表（采样间隔 mean/median/P95/P99/max、有效率、age 分布）；
   - 改一次零点/斜率，`calibration.jsonl` 记录生效且后续样本带新 `calibration_id`；空载归零按钮可用；
   - 全程不影响上膛/退膛/发射/安全保持；数据只读显示。

---

## 五、风险点与需人工确认处

1. **与 5e 定稿关系**：5e 尚未实施；5l 吸收 5e 的 8 参数、三点快照、TelemetryEvent 62 B、rubber_monitor 与「皮筋分析」页，并新增 0x14 张力质量消息、四编号/档案/数据质量/循环计数。实施时以 5l 定稿为准，5e 文档保留为历史参考。
2. **连续采样带宽与落盘量**：`TelemetryTension 0x14` 40 B 在 50 Hz 约 2 KB/s，USB CDC 无压力；`samples.jsonl` 半年 1000 循环 × 每次十几秒 × 最高约 50 Hz ≈ 百万行级，需按 session 分文件、缓冲批量写、封口 flush；回放模式不写盘。
3. **循环计数边界**：`latch_state` 3 帧防抖沿用 5e；探测判已锁住/测试上膛/退膛都开启循环；连接中途断开按 `disconnect` 封口，不丢号；提供手动补记来源 `manual`。
4. **时间基准**：C 板 `board_ms` 开机计时会复位；跨日/半年分析用 DartStudio 电脑墙上时钟（ISO 本地时间 + 时区），两者都存；`elapsed_days` 由 `registration_time`/上次记录计算。
5. **标定/零漂**：传感器安装/换套可能改变零点；建议每次场次前做空载归零并留 `calibration.jsonl` 记录；`calibration_id` 随每条记录存，分析时可分段。
6. **实际采样频率未知**：当前 RS485 轮询率取决于波特率/站配置（9600 慢、115200 快），台架实测后再定质量表口径；必要时通过现有「RS485配置」把双站设 80 Hz + 115200。
7. **需人工确认**：`set_id`/`session_id` 命名格式（默认 `20261215_AM_01` 风格场次、`S001` 套号）；`calibration_id` 用版本号还是哈希；`samples.jsonl` 全速率记录是否接受月量级存储（可改按场次 CSV 压缩）。默认按 A 版上述默认值执行，无安全影响。
8. **真值边界**：`双端标量和` 不称合力；`双端差值` 不直接解释为传递/能量损耗；不接入控制/安全；不改 `twin.py`。

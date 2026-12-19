# 任务 5l：皮筋衰减监测与科研数据档案（B 版实施方案）

- **日期**：2026-12-15
- **任务号**：5l
- **状态**：已规划
- **工作区基线**：
  - `dart-fw/`：分支 `dart-launcher`，HEAD `e4f6f98`
  - `dart-fw/Modules/local/DartLauncher/`：分支 `snapshot/local-working-copy`，HEAD `32a5016` + 未提交改动（5d..5k，含 5k 新增 `TelemetryVision=0x12` 26 B）
  - `tools/dart_studio/`：独立上位机目录（已同步至 GitHub `feibiao main` `b3feb9e` + 本地未 push 的 5k 改动）
- **参考文档**：`plans/tasks/5e-rubber-stability-monitoring-final.md`（未实施）、`plans/tasks/4h-rs485-tension-calibration.md`、`plans/rules-2027-dart.md` 第五节第 15 条

---

## 1. 任务范围、与 5e 的关系及阶段划分

### 1.1 研究定位与不可违背的约束

本计划面向**多套皮筋、小样本、非平衡、不等时间间隔的半年期（约 180 天、合计 ≤1000 循环）纵向观测研究**，服务于科研数据档案留存与工程状态监测。全栈实现须严守以下原则：

1. **试样与测量边界**：独立试样单元为**套（Set）**，整套安装、整套更换，不拆分不跨套共用；皮筋侧物理量**仅有左右两端传感器拉力**（raw 与换算 N），无长度/应变/温度测量。
2. **统计层级与术语规范**：严格区分四级层级——`套（独立单元）→ 场次（重复观测）→ 循环（重复观测，可能序列相关）→ 循环内左右通道与连续采样点（配对、时间相关）`。全栈字段、日志、导出表与 UI 统一采用**左端观测力**、**右端观测力**、**双端均值**、**双端差值**（左−右）、**双端标量和**（左+右）；**严禁将双端标量和称为“合力”**，**严禁将左右差值直接标注或解释为“传递损耗”**。
3. **循环计数与有效性解耦**：一次完整拉伸与卸载 = 1 次循环（发射、退膛、测试上膛均计入）；即使当次传感器离线、陈旧或数据无效，仍照常分配 `global_cycle_id` 与递增该套 `cycle_count`，仅打无效标记，**绝不因无效记录将后续编号前移**。
4. **宏观结论边界**：统计与前端提示严格限定在宏观观测（描述统计、趋势与时间相关性、重复性、测量不确定度与数据质量），不做化学老化机理推断、不做本构参数反演、不承诺疲劳寿命/失效曲线。
5. **安全红线**：拉力读数与皮筋参数**只用于遥测、日志、档案、统计与人工提示，绝不接入任何发射/安全/执行器控制闭环**。

### 1.2 与未实施任务 5e 的关系（取代并升级 5e）

`plans/tasks/5e-rubber-stability-monitoring-final.md` 目前处于「已规划、未实施」状态。**任务 5l 直接吸收并升级 5e，实施 5l 后 5e 标记为由 5l 取代，不再单独实施 5e**：

| 5e 原设计项 | 5l 处置 | 说明与升级原因 |
|---|---|---|
| 8 项在线调参 `ParamId 37..44`（左右零点/斜率、`RubberRefF1/F2`、`RubberMaxHoldSec`、`RubberAgingWarnPct`）及 `host_port.cpp` `cur_vals` 扩至 64 | **采纳** | 沿用 `F = (raw - zero) * scale` 零点符号约定与 `CanWriteParams(gate)` 门控；保留 8 项白名单与 `导出 Diff`。 |
| `SafetyState` 只读拉力字段与 `ShotRecord` 三点快照 + 有效位 | **扩展** | 5e 只存双端之和，丢弃左右分通道信息；5l 改为在 `ShotRecord` 与 `TelemetryEvent` 中**分别保留左右两端**的三点观测力（6 个值），双端均值/差值/标量和均作为派生列计算。 |
| `TelemetryEvent` 尾部扩展（50→62 B） | **扩展为 68 B** | 前 50 B 不动，尾部追加 18 B（左右三点观测力 + `wait` + `bottom` + `source` + `tension_flags`），仍远小于 `kStudioMaxPayload=112`，100% 兼容 50 B 旧录包。 |
| 双通道原始质量指标缺失 | **新增 `TelemetryTension=0x13`（42 B）** | `TelemetryFast` 已占 103/112 B，无法塞入左右 `age_ms / valid / samples / timeouts / exceptions / errors / active_baud_code`；新增独立消息 `0x13`（紧跟 5k 的 `0x12`）完整上报，不改 `TelemetryFast` 103 B 结构。 |
| `rubber_monitor.py`（`shots/holds/param_changes`） | **升级为 `rubber_archive.py`** | 补齐科研四编号（`set_id / session_id / global_cycle_id / cycle_count`）、`sets / sessions / calibrations / cycles / traces / quality_reports` 关系型档案、三套时间体系（日历/经过天数/板内 ms）、循环计数与有效性解耦、每场次/通道数据质量表与四级样本量统计。 |
| 前端「皮筋分析」标签页、空载归零、阶段 B 建议力 | **扩展并规范术语** | 升级为「皮筋档案与监测」页：增加试样登记/换套、场次管理、标定版本管理、离线循环补录、数据质量表、多表 CSV/JSON 打包导出；修正所有“合力”措辞；阶段 B 建议力保留并标注“工程调参参考，非科研结论”。 |

### 1.3 阶段划分

| 阶段 | 目标 | 核心交付物 |
|---|---|---|
| **阶段 1：固件纯逻辑** | 标定换算与 8 项调参白名单；`ShotRecord` 左右三点观测力快照；`TelemetryEvent` 68 B 与 `TelemetryTension=0x13` 42 B 编解码；主机单测 | `src/dart_params.hpp`、`src/tunable_params.{hpp,cpp}`、`src/safety.hpp`、`src/launch_sequence.{hpp,cpp}`、`src/host_protocol.{hpp,cpp}`、`test/host_test.cpp` |
| **阶段 2：固件适配层** | `HostPort` 扩容 `ParamList` 缓冲并节流发送 `0x13`；`LauncherHardware` 用在线参数换算力值、填 `SafetyState` 与 `TelemetryEvent` 68 B、`OnMonitor` 打印短行 `Dart shotF`；同步 README | `src/hw/host_port.{hpp,cpp}`、`src/hw/launcher_hw.{hpp,cpp}`、`README.md` |
| **阶段 3：上位机协议与科研档案后端** | `protocol.py` 解码 `0x13` 与 50/68 B `0x11`；新增 `rubber_archive.py` 实现四编号、试样/场次/标定/循环/轨迹/质量表与多表导出；`server.py` 接入 WS 指令与 HTTP 导出接口 | `tools/dart_studio/protocol.py`、`tools/dart_studio/rubber_archive.py`、`tools/dart_studio/server.py` |
| **阶段 4：上位机前端与全套单测** | `web/index.html`（及少量 `style.css`）新增「皮筋档案与监测」页与「Tension / 皮筋」参数组；补齐 `test_protocol.py`、`test_rubber_archive.py`、`test_sessions.py` | `tools/dart_studio/web/{index.html,style.css}`、`tools/dart_studio/test_{protocol,rubber_archive,sessions}.py` |
| **阶段 5：离线与实车验收** | 跑通主机单测、纯逻辑检查、固件 `-j 1` 编译与 `app_main.cpp.obj` 核查、DartStudio 单测与 JS `node --check`，产出实车核对清单 | 验证报告与实车测试记录 |

### 1.4 明确不做的事项（红线）

- **不接入任何发射/安全/执行器控制闭环**：不改 `Safety::FireBlocker`、`SliderMustHold`、`LockOpenAllowed`、`MotorAxis`、`SliderPair` 及 `LaunchSequence` 状态跳转条件。
- **不改 5k 已落地的 16 B 视觉帧与 `TelemetryVision (0x12)`**，不修改 `src/vision_frame.*`。
- **不改 `TelemetryFast`（103 B）与 `HelloAck`（8 B）字节结构**，保证既有 5a..5k 录包与回放完全兼容。
- **不包含“串口数据协议大改 / 小电脑双向收发 / C 板报错推上位机监听”**（另案独立规划）。
- **不修改 `tools/dart_studio/twin.py` 与 `test_twin.py`**。
- **不修改 BSP / CubeMX / `artisans_dart.yaml` / `libxr_config.yaml` / `xrobot.lock`**。
- **不运行 `xrobot setup --update`、不执行 `git commit` / `git push`**。

---

## 2. 分阶段改动文件、数据结构与统计口径

### 2.1 阶段 1：固件纯逻辑（`dart-fw/Modules/local/DartLauncher/src/`）

纯逻辑红线：`src/` 不得 `#include` 任何 LibXR / STM32 / CMSIS / FreeRTOS / `main.h` 或使用 `#define`；无动态内存分配；仅在外部协议与参数边界做合法性检查。

1. **`src/dart_params.hpp`**：
   - 新增命名常量（与 4h 标定等价）：
     - `kTensionLeftZero = -5.0`、`kTensionLeftScale = 2.06`
     - `kTensionRightZero = -4.0`、`kTensionRightScale = 2.06`
     - `kRubberRefF1 = 0.0`、`kRubberRefF2 = 0.0`
     - `kRubberMaxHoldSec = 30.0`、`kRubberAgingWarnPct = 10.0`
     - `constexpr std::uint32_t kTensionFreshMs = 250;`
   - 新增纯逻辑换算函数：
     - `double TensionRawToNewton(std::int32_t raw, double zero, double scale);` → `(static_cast<double>(raw) - zero) * scale`
     - `std::int16_t TensionNewtonToX10(double force_n);` → 有限值乘 10 后夹紧到 `[-32767, 32767]` 四舍五入（非有限返回 0）。

2. **`src/tunable_params.hpp` & `src/tunable_params.cpp`**：
   - `ParamId` 追加 `37..44`（共 8 项，与 5e 编号完全一致）：
     - `37: TensionLeftZero`（`kTensionLeftZero`, `[-10000, 10000]`, `clamp=false`）
     - `38: TensionLeftScale`（`kTensionLeftScale`, `[0.01, 50.0]`, `clamp=false`）
     - `39: TensionRightZero`（`kTensionRightZero`, `[-10000, 10000]`, `clamp=false`）
     - `40: TensionRightScale`（`kTensionRightScale`, `[0.01, 50.0]`, `clamp=false`）
     - `41: RubberRefF1`（`kRubberRefF1`, `[0.0, 500.0]`, `clamp=false`）
     - `42: RubberRefF2`（`kRubberRefF2`, `[0.0, 800.0]`, `clamp=false`）
     - `43: RubberMaxHoldSec`（`kRubberMaxHoldSec`, `[1.0, 600.0]`, `clamp=true`）
     - `44: RubberAgingWarnPct`（`kRubberAgingWarnPct`, `[1.0, 50.0]`, `clamp=true`）
   - `RuntimeParams` 追加对应 8 个 `double` 字段，补齐 `kParamTable`、`ReadField`、`WriteField`；`SchemaHash()` 自动变化以触发上位机刷新参数表。

3. **`src/safety.hpp`**：
   - `SafetyState` 末尾增加只读字段（注释明确仅给发射记录用，安全判断不看）：
     ```cpp
     double tension_left = 0, tension_right = 0; // 左右端观测力 N，仅用于记录
     bool tension_valid = false; // 双通道均有效且 age_ms <= kTensionFreshMs
     ```

4. **`src/launch_sequence.hpp` & `src/launch_sequence.cpp`**：
   - 新增有效位掩码：
     - `constexpr std::uint8_t kShotTensionPreValid = 1u << 0;`
     - `constexpr std::uint8_t kShotTensionLockValid = 1u << 1;`
     - `constexpr std::uint8_t kShotTensionUnlockValid = 1u << 2;`
   - `ShotRecord` 新增左右分通道三点观测力：
     ```cpp
     double pre_left = 0, pre_right = 0;
     double lock_left = 0, lock_right = 0;
     double unlock_left = 0, unlock_right = 0;
     std::uint8_t tension_flags = 0;
     ```
   - 采样时机（与 5e 一致，但保留左右分通道）：
     1. **蓄力前（pre）**：`ExpandCock()` 或从 `Released` 起步的 `ExpandLoad()` 展开时，若 `state.latch_state == LatchState::Released && state.tension_valid`，暂存 `pre_left_ / pre_right_` 并置 `pre_valid_ = true`；从已 `Latched` 起步装填或进入 `Probe` 时显式清 `pre_valid_ = false`。
     2. **锁止瞬间（lock）**：`Condition::LatchCheck` 通过写 `latch_record_` 时，若 `pre_valid_` 拷入 `pre_left/right` 并置 `kShotTensionPreValid`（随后清 `pre_valid_`）；若 `state.tension_valid` 写入 `lock_left/right` 并置 `kShotTensionLockValid`。`Condition::Probe` 判 `Latched` 时只写 `lock_left/right` 及 `kShotTensionLockValid`。
     3. **解锁前（unlock）**：`Action::Unlock` 写 `last_shot_` 时，若 `state.tension_valid` 写入 `unlock_left/right` 并置 `kShotTensionUnlockValid`。

5. **`src/host_protocol.hpp` & `src/host_protocol.cpp`**：
   - `HostMsgType` 新增 `TelemetryTension = 0x13`（紧跟 5k 的 `TelemetryVision = 0x12`）。
   - **`TelemetryEventPayload`（0x11）尾部追加 18 B（50 → 68 B ≤ 112 B，前 50 B 不变）**：

| 偏移 | 字段名 | 类型 | 字节 | 说明 |
|---:|---|---|---:|---|
| 0..49 | （保持现有字段不变） | — | 50 | 兼容既有 50 B 录包 |
| 50..51 | `shot_pre_l_x10` | `int16_t` | 2 | 蓄力前左端观测力 × 10（0.1 N） |
| 52..53 | `shot_pre_r_x10` | `int16_t` | 2 | 蓄力前右端观测力 × 10（0.1 N） |
| 54..55 | `shot_lock_l_x10` | `int16_t` | 2 | 锁止瞬间左端观测力 × 10（0.1 N） |
| 56..57 | `shot_lock_r_x10` | `int16_t` | 2 | 锁止瞬间右端观测力 × 10（0.1 N） |
| 58..59 | `shot_unlock_l_x10` | `int16_t` | 2 | 解锁前左端观测力 × 10（0.1 N） |
| 60..61 | `shot_unlock_r_x10` | `int16_t` | 2 | 解锁前右端观测力 × 10（0.1 N） |
| 62..63 | `shot_wait_x10` | `uint16_t` | 2 | 锁止到解锁等待时长 × 10（0.1 s，饱和 65535） |
| 64..65 | `shot_bottom_x10` | `int16_t` | 2 | 慢压找底位置 × 10（0.1 mm） |
| 66 | `shot_source` | `uint8_t` | 1 | `LatchSource`（0=None, 1=Press, 2=Probe） |
| 67 | `shot_tension_flags` | `uint8_t` | 1 | `bit0=pre_valid, bit1=lock_valid, bit2=unlock_valid` |

   - **新增 `TelemetryTensionPayload`（0x13）与 `EncodeTelemetryTension`（固定 42 B，小端）**：

| 偏移 | 字段名 | 类型 | 字节 | 说明 |
|---:|---|---|---:|---|
| 0..3 | `board_ms` | `uint32_t` | 4 | C 板开机单调毫秒时间戳（仅板内时间） |
| 4 | `active_baud_code` | `uint8_t` | 1 | 当前 RS485 波特率码（0..5，0xFF=未知） |
| 5 | `flags` | `uint8_t` | 1 | `bit0=left_valid, bit1=right_valid, bit2=left_fresh, bit3=right_fresh` |
| 6..9 | `left_raw` | `int32_t` | 4 | 左端（站号 2）原始读数 |
| 10..11 | `left_force_x10` | `int16_t` | 2 | 左端观测力 × 10（0.1 N） |
| 12..13 | `left_age_ms` | `uint16_t` | 2 | 左端帧龄 ms（`!valid` 或超限饱和 `0xFFFF`） |
| 14..17 | `left_samples` | `uint32_t` | 4 | 左端累计有效采样计数 |
| 18..19 | `left_timeouts` | `uint16_t` | 2 | 左端超时计数（饱和 `0xFFFF`） |
| 20..21 | `left_exceptions` | `uint16_t` | 2 | 左端 Modbus 异常计数（饱和 `0xFFFF`） |
| 22..23 | `left_errors` | `uint16_t` | 2 | 左端帧/CRC/串口错误计数（饱和 `0xFFFF`） |
| 24..27 | `right_raw` | `int32_t` | 4 | 右端（站号 1）原始读数 |
| 28..29 | `right_force_x10` | `int16_t` | 2 | 右端观测力 × 10（0.1 N） |
| 30..31 | `right_age_ms` | `uint16_t` | 2 | 右端帧龄 ms（`!valid` 或超限饱和 `0xFFFF`） |
| 32..35 | `right_samples` | `uint32_t` | 4 | 右端累计有效采样计数 |
| 36..37 | `right_timeouts` | `uint16_t` | 2 | 右端超时计数（饱和 `0xFFFF`） |
| 38..39 | `right_exceptions` | `uint16_t` | 2 | 右端 Modbus 异常计数（饱和 `0xFFFF`） |
| 40..41 | `right_errors` | `uint16_t` | 2 | 右端帧/CRC/串口错误计数（饱和 `0xFFFF`） |

6. **`test/host_test.cpp`**：新增 `TestFiveL()` 并在 `main()` 注册，覆盖：
   - 8 项新参数（`ParamId 37..44`）范围校验、门控拒绝、双缓冲切换与 `ResetAll`；
   - `TensionRawToNewton`（默认 `-5/-4, 2.06` 与旧公式等价）与 `TensionNewtonToX10` 溢出/NaN 边界；
   - `LaunchSequence` 左右三点采样（正常上膛发射、`Probe` 路径无 `pre`、连发半程装填不串用 `pre`、传感器离线不阻塞流程）；
   - `EncodeTelemetryEvent` 精确 68 B 与 `EncodeTelemetryTension` 精确 42 B 布局验证；`EncodeTelemetryFast` 仍为 103 B、`EncodeTelemetryVision` 仍为 26 B。

---

### 2.2 阶段 2：固件适配层（`dart-fw/Modules/local/DartLauncher/src/hw/`）

1. **`src/hw/host_port.hpp` & `src/hw/host_port.cpp`**：
   - `ParamList` 处理中 `cur_vals` 数组由 `48` 扩至 `64`（防止 44 项参数将来继续扩容截断）。
   - `PublishSnapshot()` 增加 `const TelemetryTensionPayload &tension` 参数（或独立保存 `tension_snapshot_` 随 `snapshot_mutex_` 原子更新）。
   - `HostPort::ThreadMain()` 在 `session_active_` 为真时发送 `HostMsgType::TelemetryTension (0x13)`：
     - **节流规则**：当 `left_samples != last_sent_tension_l_` 或 `right_samples != last_sent_tension_r_` 且距上次发送 `>= 50 ms`（最高 20 Hz）时发送；无新样本时每 `500 ms`（2 Hz）保底发送，保证上位机准确观测 `age_ms` 增长与离线。
     - 编码缓冲 42 B，不增大线程栈（维持 2048 B）。

2. **`src/hw/launcher_hw.hpp` & `src/hw/launcher_hw.cpp`**：
   - `RefreshState()` / `State()`：读取 `tension_rs485_.Read()`，按 `active_params_` 的 `tension_left/right_zero` 与 `tension_left/right_scale` 计算左右观测力写入 `state_.tension_left / tension_right`，当且仅当 `left.valid && right.valid && left.age_ms <= kTensionFreshMs && right.age_ms <= kTensionFreshMs` 时置 `state_.tension_valid = true`（不参与任何安全判断）。
   - `PublishHostSnapshot(double now)`：
     - 用 `active_params_` 替换原硬编码 `(raw+5)*20.6` / `(raw+4)*20.6`，填充 `TelemetryFast`（仍 103 B）；
     - 填充 `TelemetryEvent` 新增 18 B（左右三点观测力、wait、bottom、source、flags）；
     - 组装 `TelemetryTensionPayload`（42 B，含 `active_baud_code` 与左右 `raw / force_x10 / age_ms / samples / timeouts / exceptions / errors / flags`）传入 `host_port_.PublishSnapshot(...)`。
   - `OnMonitor()`：在既有 `Dart shot` 打印后另起一行短文本（严格 `< 80 B`，无空 `%s`，避免 128 B 缓冲截断）：
     `Dart shotF n=%u pre=%s lk=%s ul=%sN\r\n`（各点按有效位格式化为 `L/R`，无效打 `-/-`）。

3. **`dart-fw/Modules/local/DartLauncher/README.md`**：补充 8 项皮筋参数、`TelemetryTension (0x13)`、`TelemetryEvent (68 B)` 与 `Dart shotF` 打印说明。

---

### 2.3 阶段 3：上位机协议与科研档案层（`tools/dart_studio/`）

#### 2.3.1 `tools/dart_studio/protocol.py`

- `MsgType` 新增 `TELEMETRY_TENSION = 0x13`。
- `TelemetryEvent` 新增带默认值的 10 个字段（`shot_pre_l_n, shot_pre_r_n, shot_lock_l_n, shot_lock_r_n, shot_unlock_l_n, shot_unlock_r_n, shot_wait_s, shot_bottom_mm, shot_source, shot_tension_flags`）；`decode_telemetry_event()` 兼容 50 B 旧录包与 68 B 新帧（`<hhhhhhHhBB`）。
- 新增 `TelemetryTension` dataclass 与 `decode_telemetry_tension(payload: bytes) -> TelemetryTension`（格式串 `"<IBBihHIHHHihHIHHH"`，严格 42 B，不足抛 `ValueError`），提供便捷属性 `left_valid / right_valid / left_fresh / right_fresh` 及派生属性 `mean_force_n / diff_force_n / scalar_sum_n`。

#### 2.3.2 新增 `tools/dart_studio/rubber_archive.py`（核心科研档案与数据质量引擎）

存储目录：`tools/dart_studio/rubber_archive/`（惰性创建，追加写抗断电；`ReplayTransport` 回放模式**严格只做内存分析不写盘**）。

1. **四编号与全局状态索引（`archive_state.json`）**：
   - `set_id`：试样套编号（如 `SET-001`，用户登记或换套时生成；未显式登记时默认挂在 `SET-UNASSIGNED` 并在 UI 醒目提示“未登记试样，请尽快确认或迁移”）；
   - `session_id`：场次编号（如 `SES-20261215-001`，每次连接真实串口/桥接自动开启一场，断开或手动结束时封口）；
   - `global_cycle_id`：全课题单调递增整数（1, 2, 3, ...，跨套跨场次永不回退）；
   - `cycle_count`：每个 `set_id` 独立维护的累计实际循环次数（自登记以来 1, 2, 3, ...；若 `known_pre_cycles` 已知，另保留派生列 `estimated_total_cycles = known_pre_cycles + cycle_count`，未知时为 `null` 不填 0）。

2. **档案表结构（JSONL 持久化 + 一键导出 UTF-8 BOM CSV）**：

   - **`sets.jsonl`（试样档案与换套审计）**：
     - 字段：`record_type`（`register | update | retire | swap`）、`set_id`、`registered_at_utc`、`first_used_date`（`YYYY-MM-DD` 或 `"unknown"`）、`history_known`（`bool`）、`known_pre_cycles`（`int | null`，**未知填 `null`/导出写 `"unknown"`，绝不填 0**）、`batch_source`、`material_note`、`storage_note`、`active`（`bool`）、`replaced_from_set_id`、`note`、`recorded_at_utc`。
   - **`sessions.jsonl`（场次档案）**：
     - 字段：`session_id`、`set_id`、`started_at_utc`、`ended_at_utc`、`operator`、`room_env_note`、`transport_mode`（`serial | bridge`）、`fw_proto_ver`、`param_schema_hash`、`studio_version`、`active_calibration_id`、`active_baud_code`、`notes`。
   - **`calibrations.jsonl`（标定版本档案）**：
     - 字段：`calibration_id`（如 `CAL-20261215-001`）、`created_at_utc`、`set_id`、`left_zero`、`left_scale`、`right_zero`、`right_scale`、`method`（`boot_default | zero_tare | weight_cal | manual_param_set`）、`operator`、`note`、`param_schema_hash`。
     - 每当 `PARAM_INFO` 初始化或 `PARAM_ACK` 成功修改 `ParamId 37..40` 时，自动比对当前最新标定版本；若数值变化则自动生成新 `calibration_id` 并写入 `calibrations.jsonl`，确保溯源不断链。
   - **`param_changes.jsonl`（参数变更审计）**：
     - 字段：`ts_utc`、`session_id`、`set_id`、`event`（`initial_snapshot | param_set | param_reset`）、`param_id`、`param_name`、`old_val`、`new_val`、`status`、`calibration_id`。
   - **`cycles.jsonl`（循环主表——每一行严格对应 1 次物理循环）**：
     - **四编号与时间**：`global_cycle_id`、`set_id`、`session_id`、`cycle_count`、`started_at_utc`、`ended_at_utc`、`elapsed_days`（相对 `set.registered_at_utc`）、`prev_cycle_gap_sec`（同套上一循环 `ended_at_utc` 间隔，首循环为 `null`）、`board_start_ms`、`board_end_ms`。
     - **循环类型与有效性（与计数解耦）**：`cycle_type`（`shot | decock | test_cock | disconnect_incomplete | manual_offline`）、`shot_number`（非发射为 `null`）、`latch_source`、`data_valid`（`bool`）、`invalid_reasons`（列表，如 `["left_offline", "right_stale", "missing_pre_point", "unregistered_set", "offline_manual_entry"]`）。
     - **双通道原始与观测力（完整保留，绝不丢弃分通道）**：
       - 三点快照（`pre / lock / unlock`）：`pre_l_n, pre_r_n, lock_l_n, lock_r_n, unlock_l_n, unlock_r_n`（无效为 `null`）、`tension_flags`；
       - 循环起止/峰值原始读数与观测力：`lock_l_raw, lock_r_raw, unlock_l_raw, unlock_r_raw`、`hold_duration_sec`、`relax_l_n, relax_r_n`、`relax_rate_l_n_per_min, relax_rate_r_n_per_min`；
       - 派生列（明确标为派生）：`lock_mean_n, lock_diff_lr_n, lock_scalar_sum_n`、`unlock_mean_n, unlock_diff_lr_n, unlock_scalar_sum_n`；
       - 通道质量摘要：`left_age_max_ms, right_age_max_ms`、`left_err_delta, right_err_delta`（本循环内 timeouts+exceptions+errors 增量）；
     - **溯源**：`calibration_id`、`param_snapshot`（当前 8 项皮筋参数）、`trace_file`、`trace_points`、`note`。
   - **`traces/<session_id>.jsonl`（连续时间点轨迹）**：
     - 在保压段（5 Hz 抽样）及离开锁止后 **10 s 恢复尾迹**（5 Hz 抽样）落盘，每点必含：`global_cycle_id, set_id, session_id, cycle_count, phase (hold|recovery), ts_utc, board_ms, t_rel_sec, left_raw, right_raw, left_n, right_n, left_age_ms, right_age_ms, left_valid, right_valid, left_samples, right_samples, left_err_total, right_err_total, mean_n, diff_lr_n, scalar_sum_n, calibration_id`。

3. **循环计数、防抖与无效循环保留规则**：
   - **进入循环**：`TelemetryFast.latch_state` 经**连续 3 帧防抖**进入 `1`（`Latched`）即开启一条活跃循环，立即锁定当前 `set_id / session_id / calibration_id`、记下 `started_at_utc` 与 `board_start_ms`。
   - **防抖抗抖动**：防抖窗口内单帧毛刺不触发开循环；已在活跃循环中时，离开 `Latched` 同样需连续 3 帧非 `1` 才转入 10 s 恢复尾迹阶段。
   - **结束原因判定**：
     - 离开 `Latched` 前后 `2 s` 内收到 `TelemetryEvent.shot_number` 递增 → `cycle_type = "shot"`，合入 `TelemetryEvent` 的左右三点观测力与 `shot_wait_s`、`shot_bottom_mm`；
     - 未见 `shot_number` 递增且滑块回升至停靠位或收到退膛步骤名 → `cycle_type = "decock"`（若用户手动标记为测试上膛则支持标注 `test_cock`）；
     - 活跃循环中串口断开 → 立即封口 `cycle_type = "disconnect_incomplete"`。
   - **编号分配与无效保留**：每次封口**无条件**递增 `global_cycle_id` 与该套 `cycle_count` 并写入 `cycles.jsonl`。当 `!(left_valid && right_valid)`、保压期有效点比例 `< 80%`、存在通道通信错误暴增或 `set_id == "SET-UNASSIGNED"` 时，置 `data_valid = false` 并填充 `invalid_reasons`，**不删除、不跳过编号**。
   - **未锁止测试上膛 / 离线循环补录**：提供 WS 指令 `rubber_record_manual_cycle`，允许操作手对未连上位机或未达锁止位但实际拉伸卸载的循环手动补录 1~N 次（`cycle_type = "manual_offline"` 或 `"test_cock"`，`data_valid = false`），保证物理 `cycle_count` 连续准确。

4. **数据质量统计口径（每场次 / 分通道自动生成 `quality_reports/<session_id>_quality.json`）**：
   - 基于场次内收到的全部 `TelemetryTension (0x13)` 帧，按 `channel ∈ {left, right}` 分别统计：
     - **观测帧总数** `n_frames`、**新样本数**（`samples` 递增次数）`n_new_samples`、**重复帧数**（`samples` 未变）`n_duplicate`、**有效帧数**（`valid && age_ms <= 250`）`n_valid`、**缺失帧数**（`!valid`）`n_missing`、**陈旧帧数**（`valid && age_ms > 250`）`n_stale`，以及各自占比；
     - **实际采样间隔**（相邻两次 `samples` 递增的 `board_ms` 差值，过滤重启回退）：`mean_ms / median_ms / std_ms / p95_ms / p99_ms / max_ms` 与固定分箱直方图（`<20, 20-50, 50-100, 100-150, 150-250, 250-500, >=500 ms`）；
     - **`age_ms` 分布**（仅 `valid` 帧）：`median_ms / p95_ms / max_ms`；
     - **通信错误增量**：`timeouts_delta / exceptions_delta / errors_delta`；
     - **标定历史完整性**：`calibration_complete`（`bool`，检查本场次所有循环是否均关联有效 `calibration_id` 且无未追踪的参数偏移）；
   - **论文四级样本量汇总**（跨所有已归档数据实时聚合）：
     - `n_sets`（已登记试样套数）、`n_sessions`（场次数）、`n_cycles_total` / `n_cycles_valid` / `n_cycles_invalid`（循环数）、`n_trace_timepoints`（连续时间点数）、`n_channel_observations`（左右双通道原始观测值总数，明确注明为 `2 × n_trace_timepoints` 且为配对非独立观测）。

5. **导出表结构（HTTP `/api/rubber/export`）**：
   - 支持按 `kind=sets | sessions | calibrations | cycles | traces | quality | param_changes` 导出 UTF-8 BOM CSV（带 `set_id` / `session_id` 可选过滤），以及 `kind=bundle` 一键下载 ZIP 研究档案包（含上述全部 CSV + 原始 JSONL + `manifest.json` 汇总四级样本量、术语说明与数据字典）。

#### 2.3.3 `tools/dart_studio/server.py`

- `StudioEngine` 集成 `RubberArchive`，在连接/断开真实传输时自动开启/封口场次（`ReplayTransport` 传入 `replay_mode=True` 禁止写盘）；
- `_dispatch_studio()` 喂入 `HELLO_ACK`、`TELEMETRY_FAST`、`TELEMETRY_EVENT`、`TELEMETRY_TENSION`、`PARAM_INFO`、`PARAM_ACK`，并广播 `telemetry_tension` 与增量 `rubber_update`；
- 新增 WS 指令：`rubber_get_state`、`rubber_register_set`、`rubber_switch_set`、`rubber_update_session_meta`、`rubber_create_calibration`、`rubber_record_manual_cycle`、`rubber_get_quality`；
- `StudioHTTPHandler.do_GET` 新增 `/api/rubber/export?kind=...&set_id=...&session_id=...`。

---

### 2.4 阶段 4：上位机前端与全套单测（`tools/dart_studio/`）

1. **`tools/dart_studio/web/index.html` & `web/style.css`**：
   - 在线调参 `classifyParamGroup` / `groupOrder` 新增 `"Tension / 皮筋"` 分组（8 项参数自动成组，支持 `导出 Diff`）。
   - 右侧新增「皮筋档案」标签页，严格遵守科研术语与结论边界：
     - **试样与场次条**：显示当前 `set_id`、`session_id`、该套累计 `cycle_count`、当前 `calibration_id`；提供「登记/换套」「编辑场次备注」「手动补录离线循环」「空载归零（二次确认走标准 `PARAM_SET`）」按钮；
     - **实时双通道观测卡**：分别显示**左端观测力 (N / raw / age)**、**右端观测力 (N / raw / age)**、**双端均值**、**双端差值 (L−R)**、**双端标量和**、当前保压时长（超 `kRubberMaxHoldSec` 高亮提示）、通道通信错误计数；
     - **宏观测曲线与表格**：Canvas 2D 保压+10 s 恢复松弛曲线（支持左/右/均值叠加）、按 `elapsed_days` 或 `cycle_count` 展示的纵向趋势图、最近循环表（含四编号与 `data_valid` 标签）、当前场次分通道数据质量表与四级样本量统计卡；
     - **边界声明条**：页面底部固定提示“仅宏观测记录与统计；左右为同一套配对测力非独立样本；不参与发射/安全控制”；
     - **导出按钮**：单表 CSV 与 ZIP 研究档案包一键下载。

2. **单元测试**：
   - `tools/dart_studio/test_protocol.py`：覆盖 `0x13` 42 B 编解码与短包拒绝、`0x11` 50 B 旧录包与 68 B 新帧兼容解码。
   - `tools/dart_studio/test_rubber_archive.py`（新增）：覆盖四编号单调与换套重置 `cycle_count`、3 帧防抖、发射/退膛/断连/手动补录 4 类循环、无效循环仍递增编号且标 `data_valid=false`、`known_pre_cycles` 未知保留 `null` 不填 0、标定变更自动派生 `calibration_id`、分通道采样间隔/age/错误/缺失/重复质量表计算、四级样本量统计、UTF-8 BOM CSV 与 ZIP 导出、回放模式零写盘隔离。
   - `tools/dart_studio/test_sessions.py`：验证 `StudioEngine._dispatch_studio` 正确处理 `0x13` 与 68 B `0x11` 并广播，且不破坏现有 5k `TELEMETRY_VISION` 与桥接测试。

---

## 3. 验收标准与完整验证命令

> 约束：实施期间严禁执行 `xrobot setup --update`；Windows 下固件构建强制 `-j 1`，且因 `sizeof(RuntimeParams)`、`sizeof(ShotRecord)`、`sizeof(HostPort)`、`sizeof(DartLauncher)` 均会增大，**必须核对 `app_main.cpp.obj` 同步重编**（必要时先删该 `.obj`）。

### 3.1 离线自动化验证命令（全部须 PASS）

1. **固件主机单测 + HX711 回归 + 纯逻辑依赖检查**：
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
   - **验收标准**：`host_test.exe`（含 `TestFiveL()` 及既有 `TestFiveK()` 等全套断言）与 `hx711_port_test.exe` 零警告零失败；纯逻辑依赖检查**零输出**。

2. **固件 ARM 交叉构建与 `app_main.cpp.obj` 重编核查**：
   ```powershell
   Set-Location C:\Users\Lenovo\Desktop\xrobot\dart-fw
   cmake --build --preset debug -j 1
   if ($?) { Get-FileHash build\debug\DevC.elf -Algorithm SHA256 }
   ```
   - **验收标准**：零错误零新警告；构建输出中明确包含 `app_main.cpp.obj`、`tunable_params.cpp.obj`、`launch_sequence.cpp.obj`、`host_protocol.cpp.obj`、`host_port.cpp.obj`、`launcher_hw.cpp.obj` 重编；记录 `DevC.elf` SHA-256 与 RAM/FLASH 占用。

3. **DartStudio 全套单测 + 前端 JS 语法检查 + 禁改文件核查**：
   ```powershell
   Set-Location C:\Users\Lenovo\Desktop\xrobot
   .\.venv\Scripts\python.exe -m unittest discover -s tools\dart_studio -p "test_*.py" -v
   node --check tools\dart_studio\web\scope.js
   .\.venv\Scripts\python.exe -c "import re, pathlib, subprocess, tempfile; html = pathlib.Path('tools/dart_studio/web/index.html').read_text(encoding='utf-8'); js = re.findall(r'<script>([\s\S]*?)</script>', html)[-1]; p = pathlib.Path(tempfile.gettempdir()) / 'dart_studio_inline_check.js'; p.write_text(js, encoding='utf-8'); subprocess.run(['node', '--check', str(p)], check=True)"
   ```
   - **验收标准**：`test_protocol.py`、`test_rubber_archive.py`、`test_sessions.py`、`test_twin.py` 全绿；`scope.js` 与 `index.html` 内联 JS 通过 `node --check`；确认 `tools/dart_studio/twin.py` 与 `src/vision_frame.*` 未被改动。

### 3.2 台架 / 实车验收项（烧录后由用户执行）

1. **参数与标定溯源**：连接 DartStudio，「在线调参」出现「Tension / 皮筋」8 项参数；执行一次空载归零或改斜率后，实时左右端观测力同步变化，`calibrations.jsonl` 自动生成新 `calibration_id`，`导出 Diff` 可正确回填 `dart_params.hpp`。
2. **循环计数与有效性解耦**：
   - 登记试样 `SET-001` 并建场次；完成 1 次上膛→保压 15 s→发射与 1 次上膛→保压 10 s→退膛；核对 `cycles.jsonl` 依次记录 `cycle_count=1, 2`、`cycle_type=shot, decock`、左右三点观测力完整、`traces/<session_id>.jsonl` 含保压与 10 s 恢复尾迹；
   - 拔掉一路 RS485 传感器线再做 1 次退膛：发射/退膛流程**不受任何阻塞或报故障**，`cycle_count` 照常递增为 `3`，该条记录 `data_valid=false` 且 `invalid_reasons` 准确标出离线通道；恢复接线后下一循环编号为 `4`。
3. **数据质量与导出**：断开结束场次后自动生成 `quality_reports/<session_id>_quality.json`，核对左右通道采样间隔、age 分布、通信错误计数与四级样本量；下载 ZIP 档案包在 Excel/Python 中核对无乱码、无“合力”误用、未知字段不填 0。
4. **5k 兼容性**：在 Linux 小电脑同时运行 `bridge_agent.py --vision-pty` + 视觉节点 + DartStudio 时，视觉 `0x12` 与皮筋 `0x13` / `0x11` 并发无丢帧、无 CRC 错误飙升。

---

## 4. 风险点与需人工确认处

| 编号 | 风险点 / 待确认项 | 影响说明 | 建议默认值 / 处置策略 |
|---:|---|---|---|
| **R1** | **落盘量与采样频率（半年 180 天 / ≤1000 循环）** | 50 Hz 全量写盘半年会产生数 GB 冗余；而只存循环均值又丢失连续松弛过程与通道质量明细 | **默认分层落盘**：`cycles.jsonl` 每循环 1 行（1000 行 < 1 MB）；`traces/<session_id>.jsonl` 仅在保压 + 10 s 恢复期按 **5 Hz** 抽样（单循环约 200 点，1000 循环合计约 20~40 MB）；数据质量统计在内存增量聚合、场次封口与每 60 s 刷写摘要 JSON，不把 50 Hz 原始全帧全天候落盘（需要全帧时仍用现有手动「录包」）。 |
| **R2** | **时间基准（Linux 小电脑无联网/无 RTC 电池风险）** | 若小电脑断电后系统时钟回退到 1970 或漂移，会污染 `started_at_utc`、`elapsed_days` 与 `prev_cycle_gap_sec` | 上位机启动场次时检测墙上时钟是否早于最近一条历史记录时间或早于 2026-01-01：若异常则在 UI 弹窗告警并标记 `clock_suspect=true`，同时保留单调递增的 `global_cycle_id` 与板内 `board_ms`；建议确认小电脑是否有 RTC 电池或开机校时习惯。 |
| **R3** | **试样登记与换套防忘机制** | 实验现场忘记点“换套”会导致两套皮筋混入同一个 `set_id`，污染独立试样单元 | 每次新建场次时在 UI 醒目展示当前生效 `set_id` 与上次使用日期，提供一键“确认沿用 / 更换新套”提示；支持事后在 `sets.jsonl` / `sessions.jsonl` 记录身份勘误审计（不静默篡改原始记录）。需用户确认：`SET-001` 首套初始档案由用户在实车首日手动录入，还是先预置模板。 |
| **R4** | **标定管理与开机默认系数一致性** | 调参仅改 RAM，C 板重启会恢复 `dart_params.hpp` 编译默认值；若忘记 `导出 Diff` 回填，不同场次标定会跳变 | 每次连接收到 `PARAM_INFO` 后自动核对左右零点/斜率，与上一次 `calibration_id` 一致则复用，不一致则自动新建 `calibration_id` 并提示“标定系数与上次不同”；因原始 `left_raw / right_raw` 完整留存，事后仍可用确定标定版本重算 `N`。 |
| **R5** | **循环边界（未锁止的测试上膛与离线发射）** | 若操作手做“只拉到半程未锁止就松回”的测试上膛，或未开 DartStudio 直接打靶，自动状态机无法捕获 | `latch_state` 3 帧防抖自动捕获所有进入锁止的发射与退膛循环；对未锁止测试上膛或离线循环，提供前端「手动补录循环」入口（`data_valid=false`），确保 `cycle_count` 物理计数不漏。需确认是否需要固件侧也增加一个开机级 `cock_attempts` 计数辅助核对（当前不强制）。 |
| **R6** | **串口带宽与 5k 改动兼容性** | 5k 已新增 `0x12 TelemetryVision`（26 B，10~20 Hz）及小电脑 `bridge_agent` 单口复接；叠加 `0x13` 与 68 B `0x11` 需确保不拥塞 | `0x13` 帧长 50 B，实测 9600 波特约 8 Hz（`0.4 KB/s`）、115200 限频 20 Hz（`1.0 KB/s`）；`0x11` 仅 1 Hz 或新发时发（`+18 B/s`）；与 50 Hz `TelemetryFast`（`~5.6 KB/s`）和 `0x12`（`~0.7 KB/s`）合计 `< 7.5 KB/s`，远低于 USB CDC 与 115200 串口（`~11.5 KB/s`）承载上限；且 5l 不改动 `0x12`、`0xA5`、`bridge_agent.py` 复接逻辑。 |
| **R7** | **`sizeof(DartLauncher)` 增大导致增量编译踩内存** | `RuntimeParams`、`ShotRecord`、`HostPort` 均增大，若 `app_main.cpp.obj` 未重编会引发 `.bss` 越界 `HardFault` | 强制单线程 `cmake --build --preset debug -j 1` 并在验收日志核对 `app_main.cpp.obj` 重编。 |

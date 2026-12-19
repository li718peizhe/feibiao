# 任务 5e 定稿方案：皮筋稳定性/衰老后台自动采集、在线标定调参与 Dart shot 拉力快照

- **状态**：已规划
- **日期**：2026-12-01
- **任务号**：5e
- **工作区基线**：
  - `dart-fw/`：分支 `dart-launcher`，HEAD `e4f6f98`
  - `dart-fw/Modules/local/DartLauncher`：分支 `snapshot/local-working-copy`，HEAD `ced758f` + 本地未提交改动（任务 5d + 换弹重装反向标定，**本任务在其上增量开发，严禁回退或清理现有改动**）
  - `tools/dart_studio/`：无独立 Git 仓（含任务 5a/5b/5c/5d）
- **参考**：`plans/rules-2027-dart.md` 第五节第 15 条、`plans/tasks/4h-rs485-tension-calibration.md`、`handoff.md`

---

## 1. 方案对比与采纳（A 版主对话 vs B 版 planner）

| 分歧点 | A 版（`5e-proposal-main.md`） | B 版（`5e-proposal-planner.md`） | 最终采纳与理由 |
|---|---|---|---|
| **1. 零点符号约定** | `(raw + offset) * scale`，`kTensionLeftOffset = 5.0` / `Right = 4.0` | `(raw - zero) * scale`，`kTensionLeftZero = -5.0` / `Right = -4.0` | **采纳 B 版**。空载原始读数即 `-5`/`-4`，与 `4h` 标定公式 $F=k(r-r_0)$ 一致，且前端“空载归零”可直接写入当前 `raw` 无需取反；数学结果与现有 `(raw+5)*2.06` / `(raw+4)*2.06` 完全等价。未采纳 A 版因偏置取反易混淆。 |
| **2. 新增在线调参数量与 `ParamList` 缓冲** | 新增 6 项（左右零点/斜率 + `F1/F2`），未扩 `host_port.cpp` 缓冲 | 新增 8 项（`ParamId 37..44`，另含 `kRubberMaxHoldSec = 30.0`、`kRubberAgingWarnPct = 10.0`），并把 `host_port.cpp` `cur_vals` 由 48 扩至 64 | **采纳 B 版**。预警阈值纳入在线调参可统一走 `export_diff` 回填；`host_port.cpp` 缓冲扩容至 64 消除了后续新增参数截断隐患。未采纳 A 版仅 6 项因预警阈值会落回前端硬编码。 |
| **3. `LaunchSequence` 读取拉力与有效位** | 在 `LauncherIo` 新增虚函数 `TensionForceN()`，`ShotRecord` 无有效位掩码 | 在 `SafetyState` 沿用 `pitch` 惯例增加只读 `tension_left` / `tension_right` / `tension_valid`，`ShotRecord` 增加 `tension_flags`（bit0/1/2） | **采纳 B 版**。复用 `SafetyState` 不改动 `LauncherIo` 虚表、零破坏既有测试桩；三点有效位可精确区分“连发半程装填无有效 $F_1$”“`Probe` 无 $F_1$”“传感器离线不阻塞流程”。未采纳 A 版因无有效位易将 0 N 与无效采样混淆。 |
| **4. `TelemetryEvent` 尾部 12 B 扩展（50→62 B）** | 末尾 1 B 为 `reserved` | 末尾 1 B 传 `shot_tension_flags`（bit0/1/2） | **采纳 B 版（合并 A/B 共同字段）**。62 B 布局 `<hhhHhBB`（`f1_x10, lock_x10, unlock_x10, wait_x10, bottom_x10, source, tension_flags`）零浪费字节，兼容旧 50 B 录包。 |
| **5. 后台自动落盘格式与循环/恢复追踪** | `shots.csv` + `cycles.csv` + `relax_traces.jsonl`（含离开锁止后 10 s 恢复尾迹）+ `param_changes.jsonl`，加 `latch_state` 3 帧防抖 | `shots.jsonl` + `holds.jsonl`（5 Hz 抽样、标注结束原因 `shot`/`decock`/`disconnect`）+ `param_changes.jsonl`，HTTP `/api/rubber/export` 下载 UTF-8 BOM CSV + 历史复盘 + 空载归零快捷按钮 | **合并采纳**。落盘采用 B 版三份 JSONL（追加写抗断电、完整携带调参快照，且 `holds.jsonl` 天然覆盖发射与纯上膛→保压→退膛两种循环），同时吸收 A 版的 **`latch_state` 连续 3 帧防抖**与**离开锁止后 10 s 恢复尾迹**；导出采纳 B 版 HTTP UTF-8 BOM CSV 下载及「空载归零」快捷按钮。未采纳 A 版双 CSV 落盘因与 JSONL 冗余。 |

---

## 2. 边界与安全约束

1. **严禁将拉力接入发射/安全控制闭环**：拉力与皮筋参数仅用于遥测、发射记录、后台日志、曲线统计与人工提示；`Safety::FireBlocker`、`SliderMustHold`、`LockOpenAllowed`、`MotorAxis`、`SliderPair` 及 `LaunchSequence` 状态跳转不得依赖拉力读数或在线状态。
2. **不修改 `tools/dart_studio/twin.py` 与 `test_twin.py`**（yaw 符号修正另案处理）。
3. **不回退或清理现有 5d 与换弹重装标定改动**，不运行 `xrobot setup --update`。
4. **纯逻辑与代码规范**：`src/` 下不得包含 LibXR/HAL/FreeRTOS 头文件或 `#define`；不写防御性代码（仅在外部协议/串口/参数写入入口校验）；控制循环内无动态内存分配。
5. **保持既有安全门控与协议向后兼容**：新增 8 项参数严格沿用 `CanWriteParams(gate)`；`TelemetryEvent` 保持 50 B 旧录包兼容；回放模式（`ReplayTransport`）只做内存统计不写磁盘。

---

## 3. 分阶段实施计划与文件清单

### 阶段 1：固件纯逻辑——标定/皮筋参考参数白名单（`dart-fw/Modules/local/DartLauncher`）
- **`src/dart_params.hpp`**：
  - 新增命名 `constexpr` 常量：
    - `kTensionLeftZero = -5.0`、`kTensionLeftScale = 2.06`
    - `kTensionRightZero = -4.0`、`kTensionRightScale = 2.06`
    - `kRubberRefF1 = 0.0`、`kRubberRefF2 = 0.0`
    - `kRubberMaxHoldSec = 30.0`、`kRubberAgingWarnPct = 10.0`
  - 新增纯逻辑换算函数（放 `src/tension_modbus.hpp` 或 `src/dart_params.hpp`）：
    - `TensionRawToNewton(std::int32_t raw, double zero, double scale)` → `(static_cast<double>(raw) - zero) * scale`
    - `TensionNewtonToX10(double force_n)` → 乘 10 夹紧到 `[-32767, 32767]` 四舍五入为 `std::int16_t`（协议边界防溢出）
- **`src/tunable_params.hpp` & `src/tunable_params.cpp`**：
  - `ParamId` 追加 8 项（`37..44`）：
    - `TensionLeftZero = 37`（`kTensionLeftZero`，`[-10000, 10000]`，`clamp_on_oob=false`）
    - `TensionLeftScale = 38`（`kTensionLeftScale`，`[0.01, 50.0]`，`clamp_on_oob=false`）
    - `TensionRightZero = 39`（`kTensionRightZero`，`[-10000, 10000]`，`clamp_on_oob=false`）
    - `TensionRightScale = 40`（`kTensionRightScale`，`[0.01, 50.0]`，`clamp_on_oob=false`）
    - `RubberRefF1 = 41`（`kRubberRefF1`，`[0.0, 500.0]`，`clamp_on_oob=false`）
    - `RubberRefF2 = 42`（`kRubberRefF2`，`[0.0, 800.0]`，`clamp_on_oob=false`）
    - `RubberMaxHoldSec = 43`（`kRubberMaxHoldSec`，`[1.0, 600.0]`，`clamp_on_oob=true`）
    - `RubberAgingWarnPct = 44`（`kRubberAgingWarnPct`，`[1.0, 50.0]`，`clamp_on_oob=true`）
  - `RuntimeParams` 新增对应 8 个 `double` 字段，补齐 `kParamTable`、`ReadField`、`WriteField`。

### 阶段 2：固件纯逻辑——`ShotRecord` 三点拉力快照与 `TelemetryEvent` 兼容扩展
- **`src/safety.hpp`**：
  - `SafetyState` 新增只读字段（注释标明仅给发射记录用，安全判断不看它）：`double tension_left = 0, tension_right = 0; bool tension_valid = false;`。
- **`src/launch_sequence.hpp` & `src/launch_sequence.cpp`**：
  - 新增有效位常量：`kShotTensionPreValid = 1u << 0`、`kShotTensionLockValid = 1u << 1`、`kShotTensionUnlockValid = 1u << 2`。
  - `ShotRecord` 新增：`double pre_tension = 0, lock_tension = 0, unlock_tension = 0; std::uint8_t tension_flags = 0;`。
  - 采样规则：
    1. **蓄力前 $F_1$**：在 `ExpandCock()`（及从 `Released` 起步的 `ExpandLoad()`）开始展开时，若 `state.latch_state == LatchState::Released && state.tension_valid`，记录 `pre_tension_ = tension_left + tension_right`、`pre_tension_valid_ = true`；从已 `Latched` 起步装填或进入 `Probe` 判已锁住时显式置 `pre_tension_valid_ = false`。
    2. **锁止瞬间力**：在 `Condition::LatchCheck` 通过写 `latch_record_`（与 `latch_time_` 同拍）时，若 `pre_tension_valid_` 拷入 `pre_tension` 并置 `kShotTensionPreValid`（随后清 `pre_tension_valid_`）；若当前 `state.tension_valid` 写入 `lock_tension` 并置 `kShotTensionLockValid`。`Condition::Probe` 判 `Latched` 时只写 `lock_tension` 及对应有效位。
    3. **解锁前力 $F$**：在 `Action::Unlock` 开锁拷贝 `latch_record_` 到 `last_shot_` 时，若当前 `state.tension_valid` 写入 `unlock_tension` 并置 `kShotTensionUnlockValid`。
- **`src/host_protocol.hpp` & `src/host_protocol.cpp`**：
  - `TelemetryEventPayload` 保持前 50 B 不变，尾部追加 12 B（总 62 B ≤ 112 B）：
    - `std::int16_t shot_f1_x10 = 0;`
    - `std::int16_t shot_lock_x10 = 0;`
    - `std::int16_t shot_unlock_x10 = 0;`
    - `std::uint16_t shot_wait_x10 = 0;`
    - `std::int16_t shot_bottom_x10 = 0;`
    - `std::uint8_t shot_source = 0;`
    - `std::uint8_t shot_tension_flags = 0;`
  - 更新 `EncodeTelemetryEvent` 编码这 62 B。

### 阶段 3：固件适配层与主机/固件验证
- **`src/hw/host_port.cpp`**：
  - `ParamList` 处理中的 `std::array<float, 48> cur_vals{}` 扩容为 `64`。
- **`src/hw/launcher_hw.hpp` & `src/hw/launcher_hw.cpp`**：
  - 用 `active_params_` 的 `tension_left/right_zero` 与 `tension_left/right_scale` 替换硬编码 `(raw+5)*20.6` / `(raw+4)*20.6`；
  - 在 `State()` 快照中填入 `tension_left`、`tension_right`、`tension_valid`（两站均有样本且 `age_ms <= 250`）；
  - `PublishHostSnapshot()` 填充 `TelemetryFast`（沿用 103 B）与 `TelemetryEvent` 新增 12 B；
  - `OnMonitor()` 串口 `Dart shot` 行尾追加 `f1=%.1f lock=%.1f f=%.1fN`（按有效位无效时打印 `-`，单行总长 ≤ 115 B 防 128 B 缓冲截断）。
- **`test/host_test.cpp`**：
  - 新增/扩展测试：8 个新调参项范围与门控、`TensionRawToNewton` / `TensionNewtonToX10` 边界、三点拉力采样（正常上膛发射、`Probe` 路径、连发半程装填不串用 $F_1$、传感器离线不阻塞流程）、62 B `TelemetryEvent` 往返编解码。

### 阶段 4：上位机后端（`tools/dart_studio/`）
- **`tools/dart_studio/protocol.py`**：
  - `TelemetryEvent` 增加带默认值的 7 个字段（`shot_f1_n, shot_lock_n, shot_unlock_n, shot_wait_s, shot_bottom_mm, shot_source, shot_tension_flags`）；
  - `decode_telemetry_event()` 兼容 50 B 旧录包与 62 B 新帧（`<hhhHhBB`）。
- **`tools/dart_studio/rubber_monitor.py`**（新增）：
  - `RubberMonitor` 类，管理 `tools/dart_studio/rubber_logs/` 自动落盘（惰性创建，连接串口/桥接即默认开启，`replay_mode=True` 仅内存分析不写盘）：
    - `shots.jsonl`：检测 `shot_number` 递增自动记录每发三点力、松弛量/速率、阶段 B 建议力 $F_{\text{target}}=(F+F_2)/2$、老化衰减 % 及当前调参快照；
    - `holds.jsonl`：`latch_state` 经连续 3 帧防抖进入 `1`（已锁住）后按 5 Hz 抽样记录保压松弛曲线，离开 `1` 后继续记录 10 s 恢复尾迹，封口标注结束原因（`shot` / `decock` / `disconnect`）、保压时长、总松弛量与速率（N/min），同时覆盖发射与纯上膛→退膛耐久循环；
    - `param_changes.jsonl`：监听 `PARAM_INFO` 初始快照与 `PARAM_ACK`（`OK`/`CLAMPED`）自动记录调参审计事件；
  - 提供统计摘要计算（循环衰减趋势斜率、相对首轮/相对 $F_2$ 衰减 %、左右不均衡度 $\Delta_{LR}\%$、保压超时预警）、批次标签切换、历史日志加载与 UTF-8 BOM CSV 导出。
- **`tools/dart_studio/server.py`**：
  - `StudioEngine` 接入 `RubberMonitor`，在 `_dispatch_studio()` 喂入 `TelemetryFast`、`TelemetryEvent`、`ParamInfo`、`ParamAck`，并在 `_close_transport()` 封口当前保压段；
  - 新增 WS 指令：`rubber_get_summary`、`rubber_set_auto_log`、`rubber_set_meta`（批次标签/新建批次）、`rubber_load_history`；
  - `StudioHTTPHandler.do_GET` 新增 `/api/rubber/export?kind=shots|holds` 下载 UTF-8 BOM CSV。
- **`tools/dart_studio/test_protocol.py` & `tools/dart_studio/test_rubber.py`**（新增）：
  - 覆盖 50 B/62 B 兼容解码、3 帧防抖、保压松弛与 10 s 恢复尾迹、`shot`/`decock`/`disconnect` 区分、调参快照关联、衰减统计、UTF-8 BOM CSV 导出与回放不写盘隔离。

### 阶段 5：上位机前端（`tools/dart_studio/web/`）
- **`tools/dart_studio/web/index.html`**（及必要少量 `web/style.css`）：
  - 在线调参 `classifyParamGroup` / `groupOrder` 新增 `"Tension / 皮筋"` 分组，8 项新参数自动成组并支持搜索、重置与 `导出 Diff`；
  - 右侧新增「皮筋分析」标签页：
    1. 实时左右/合力（N）、左右不均衡度 `%`、当前保压时长（超过 `kRubberMaxHoldSec` 高亮警告）、阶段 B 中值发射力建议 $F_{\text{target}}$ 与老化预警徽章；
    2. 在线调参快捷联动条：显示当前生效标定系数、「跳至参数组」按钮、「空载归零（采当前 raw 写入 `kTensionLeftZero`/`kTensionRightZero`，二次确认弹窗，走标准 `PARAM_SET` 门控）」按钮；
    3. 后台自动记录控制栏（开关状态、当前落盘路径、实验批次标签与新建批次、导出 Shots/Holds CSV）；
    4. Canvas 2D 保压松弛多轮叠加曲线 + 循环衰减趋势折线图 + 逐发/逐循环统计表。

---

## 4. 验收标准与验证命令

### 离线验收（worker 自测 + reviewer 审查必过）
1. 固件主机测试通过（`-Wall -Wextra -Werror` 零警告），纯逻辑依赖检查无输出：
   ```powershell
   $env:PATH = "C:\Users\Lenovo\AppData\Local\Programs\Webots\msys64\mingw64\bin;" + $env:PATH
   Set-Location C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher
   $src = (Get-ChildItem src\*.cpp).FullName
   g++ -std=c++17 -Wall -Wextra -Werror -O1 -Isrc test\host_test.cpp $src -o build-host\host_test.exe
   .\build-host\host_test.exe
   Select-String -Path src\*.hpp, src\*.cpp -Pattern '#include\s*[<"](libxr|stm32|cmsis|FreeRTOS|main\.h)|#define'
   ```
2. 固件单线程编译通过、零新增警告，且**确认 `app_main.cpp.obj` 已同步重编**（因 `sizeof(DartLauncher)` 增大）：
   ```powershell
   Set-Location C:\Users\Lenovo\Desktop\xrobot\dart-fw
   cmake --build --preset debug -j 1
   Get-FileHash build\debug\DevC.elf -Algorithm SHA256
   ```
3. 上位机全部单测全绿、前端内联 JS 通过 `node --check`，且 `tools/dart_studio/twin.py` 未修改：
   ```powershell
   Set-Location C:\Users\Lenovo\Desktop\xrobot
   .\.venv\Scripts\python.exe -m unittest discover -s tools/dart_studio -p "test_*.py" -v
   ```

### 实车验收（交付后由用户现场验证）
1. 连接 DartStudio 后「在线调参」出现「Tension / 皮筋」8 项参数，修改零点/斜率后实时拉力同步变化，`导出 Diff` 输出正确。
2. 执行一次上膛→保压 15 s→发射（或退膛），串口 `Dart shot` 与 DartStudio 均正确记录 $F_1$、锁止力、解锁力与 `wait`；未手动点「录包」时 `tools/dart_studio/rubber_logs/` 自动落盘带调参快照的日志。
3. 「皮筋分析」页正确绘制松弛曲线、循环衰减表、阶段 B 建议力，CSV 导出正常，且全程不影响任何原有上膛、退膛、发射与安全保持行为。

---

## 5. 风险点与规避

1. **`sizeof(DartLauncher)` 变化踩内存（5c 历史教训）**：`RuntimeParams` 与 `ShotRecord` 增大改变类尺寸，构建务必用 `-j 1` 并核对 `app_main.cpp.obj` 时间戳/重编（必要时删除该 `.obj` 触发重编）。
2. **双仓未提交改动冲突**：严禁在 5e 实施期间运行 `xrobot setup --update` 或回退 `dart-fw/Modules/local/DartLauncher` 现有 5d/重装标定改动。
3. **100 Hz 遥测写盘阻塞**：`holds.jsonl` 严格 5 Hz 抽样并仅在事件/封口时 flush，禁止每帧同步写盘。
4. **串口 `Dart shot` 行长超 128 B**：实测确保新格式最长不超过 115 B。

---

## 6. 需人工确认处（已设安全默认值）

1. **工作区策略**：默认直接在 `dart-fw/Modules/local/DartLauncher` 现有 5d + 重装标定工作副本上增量开发 5e（保留全部未提交改动），待实车验证后再统一 checkpoint 提交。
2. **`kRubberRefF1` / `kRubberRefF2` 默认值**：默认 `0.0`（未设基准前不触发老化预警），首次上车测得基准后在上位机在线填入并 `导出 Diff` 回填。
3. **「空载归零」快捷按钮**：默认保留（仅 `Powerless`/空闲手动可用，二次确认后发标准 `PARAM_SET` 写 `kTensionLeftZero`/`kTensionRightZero`）。

# 任务 5m A 版方案（主对话）：视觉 yaw 增量闭环瞄准接入（仅 yaw、只读视觉状态之外的第一个执行器消费者）

- **日期**：2026-12-19
- **任务号**：5m
- **作者**：主对话（A 版）
- **目标工作副本**：`C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher`（分支 `snapshot/local-working-copy`，HEAD `c0efe56`，保留现有改动，**严禁运行 `xrobot setup` / `xrobot setup --update` / `xrobot gen`**）
- **上游来源**：2026-12-19 视觉组交接条目 4（“让视觉真正驱动 yaw”）；`plans/rules-2027-dart.md` 第五节第 12 条（视觉接入与瞄准步骤）；`plans/vision-protocol-v1.1.md`
- **状态**：A 版，待 B 版合稿

---

## 一、背景与需求

1. 5k 已完成且上板：C 板 USB CDC 单口滑窗解复用 `0xA5` 16 B 视觉帧，`VisionTracker` 维护在线/目标/增量 yaw/方向/`dir_sign_mismatch`/计数（200 ms 超时），只写入 `TelemetryFast.safety_flags` bit8/bit9 和 `Dart vis` 日志，**不控制任何电机**。
2. 下一步（本任务）：在允许的控制状态下读取 `host_port_.GetVisionSnapshot(now_ms)`，当 `online && has_target` 时把视觉增量 `yaw_rad` 换算成 yaw 轴目标并驱动 M2006；`direction==0`（BIAO 稳定对准 1 s 后给出）时停止调整/保持；视觉离线/无目标时保持；仍受现有软限位等安全机制约束；视觉状态本身不触发故障。
3. 已核实现状（2026-12-19 只读）：
   - `src/hw/host_port.hpp/.cpp` 已提供线程安全的 `GetVisionSnapshot(now_ms)`。
   - `src/vision_frame.{hpp,cpp}` 的 `VisionSnapshot` 字段完整：`online / ever_seen / has_target / dir_sign_mismatch / frame{yaw_rad,state,direction,distance_mode,timestamp_ms,t_offset_ms} / age_ms / rx_ok / rx_invalid`。
   - `LauncherHardware::SetYaw(double)`（`launcher_hw.cpp:1279`）目前**没有任何流程调用**；自动流程“瞄准”只等 `Aimed()`，yaw 实际停在回零中点或手动点动后的保持位置。因此本任务是第一处程序化 yaw 目标控制。
   - yaw 轴：M2006 36:1，导程 4 mm（`kYawLead=0.004`），`AxisConfig` 单位为输出轴 rad；4j 双端寻端回中后 `Minimum()/Maximum()` 由实学 `span` 决定（`±span/2−kYawEndMargin`），`SetTarget/RampTo` 内部已按该软限位 `Clamp`；`hold_on_release=true`；`kYawTolerance=0.05·2π rad`（输出轴）、`kYawVelocityTolerance=0.1·2π rad/s` 用于 `Aimed()`。
   - 现有 yaw 转向/比例与视觉“左正（逆时针）”的对应关系**从未标定**；旧几何 `YawGeometry`（`s=R·sinψ`，`kYawRadius=0.6045 m`，旧 CAD）只用于早期换算，4j 后 yaw 轴已改为输出轴 rad + 实学行程边界。按旧几何在 ψ≈0 处反推：视觉 `yaw_rad` → 输出轴 rad ≈ `2π·kYawRadius/kYawLead ≈ 949.5`；该值只能作初始默认，必须台架/实车标定。
   - 在线调参表当前 `ParamId` 1..36；`5l` 定稿占 37..44（尚未实施）；DartStudio“在线调参”按设备上报的 `ParamInfo(0x31)` 动态显示名称与范围，新增 `ParamId` 无需改上位机。
4. 相关约束：`rules-2027-dart.md` 第五节第 12 条要求“只在 yaw 停稳时用视觉：停稳后等一段（大于视觉处理+传输，估 100~150 ms），取连续几帧平均，按当前 yaw + 增量设目标，转完再看一次，偏差在容差内才发”；视觉帧 `yaw` 是**增量角**（每帧独立给“当前应转多少”，不累加），相机安装方式/光轴零点未确认；`direction` ±2° 比 25 m 命中所需约 0.15° 粗得多。

---

## 二、A 版设计

### 1. 纯逻辑控制器 `src/vision_aim.{hpp,cpp}`（新增）

不包含 LibXR/HAL/FreeRTOS 头文件；固定存储；无 `new/malloc/vector/function`。输入快照与 yaw 轴状态，输出**边沿式**动作（避免每个 10 ms 拍重复 `HoldPosition` 清积分）：

```cpp
enum class VisionAimAction : std::uint8_t { None, SetTarget, Hold };
enum class VisionAimState : std::uint8_t {
    Off, Idle, WaitSettle, Sampling, Moving, Aligned, AtLimit, Timeout, HoldNoTarget
};
struct VisionAimStatus {
    VisionAimState state;
    float target_rad;      // SetTarget 时有效（输出轴 rad）
    float error_rad;       // 本次判定用的视觉 yaw 均值
    std::uint8_t mean_frames;
    bool dir_sign_mismatch_seen;
};
```

- **门控（Gate，硬件层算好传入）**：`mode_ok = (mode==Automatic) || (mode==Manual && group==Aim)`，且 `remote_online && fault==None && !estop && !sequence_busy && yaw_homed && !any_homing && 无手动 yaw 摇杆输入`（`match_override` 且 `estop==false` 时按 Automatic 允许）。门控为假时控制器复位到 `Off/Idle`，**不改 yaw 现有目标/保持**，返回 `None`。
- **离线/无目标/符号矛盾**：`!online || !has_target || dir_sign_mismatch` → 若上一状态是 `Moving` 返回一次 `Hold`（冻结在当前位置，不继续 ramp），进入 `HoldNoTarget`；不锁存故障、不发 `SafetyFault`、不阻塞流程。离线期间不累计、不自恢复旧目标；恢复后重新从 `WaitSettle` 开始。**默认不自动回中**（回中需要运动，交由操作手/流程）。
- **单次修正循环**（静态目标、步进式）：
  1. `WaitSettle`：要求 `yaw_settled`（复用 `Settled(kYawTolerance, kYawVelocityTolerance)` 同口径输入或更严的到位判定），并保持稳定至少 `kVisionAimSettleWaitMs = 150 ms`（覆盖视觉 `t_offset` + 传输 + 成像更新；不信任 `timestamp_ms` 跨设备对齐）。
  2. `Sampling`：等待并收集 `kVisionAimSamples = 3` 帧**新到达**的合法帧（以 `rx_ok` 变化计数），要求全部 `online && has_target && !dir_sign_mismatch`，采样窗口上限 `kVisionAimSampleWindowMs = 200 ms`；任一帧无效则丢弃本次采样、回到 `WaitSettle`。取 `mean(yaw_rad)`。
  3. **对准判定**：若 `mean` 的绝对值 ≤ `kVisionYawTolerance`，或采样帧的 `direction` 全为 `Center(0)`（BIAO 稳定对准 1 s 信号），进入 `Aligned` 并保持（不发起新目标）。`Aligned` 期间只有连续 `kVisionAimRearmMs = 300 ms` 的帧满足 `direction != Center 且 |yaw| > tolerance` 才重新进入循环；防止在死区边缘反复抖。
  4. **换算与限幅**：`err = Clamp(mean, -kVisionYawMaxStep, +kVisionYawMaxStep)`；`delta = sign * scale * err`（`scale` 单位：yaw 输出轴 rad / 视觉 rad；`sign` 折入符号）；`target = Clamp(pos + delta, yaw_min, yaw_max)`（软限位由轴提供）。若 `|target - pos|` 小于最小步长（如 `0.01 rad` 输出轴，避免原地麻振）或目标被限幅后仍朝限位外推 → `AtLimit`：保持、打一条日志，等待视觉误差反向或 `direction==Center` 再复位，不反复顶限位。每轮最多 `kVisionAimMaxIterations = 3` 次修正；达到上限后保持并等待视觉状态变化重新武装（避免视觉持续给同一误差时无限追、也避免抖动）。
  5. 输出一次 `SetTarget(target)`，进入 `Moving`：等待 `yaw_settled`；超时 `kVisionAimMoveTimeout = 6 s` → 输出一次 `Hold`、进入 `Timeout`（不报故障），等重新武装（同上）。到位后回到 `WaitSettle` 进入下一轮复核；直到 `Aligned`。
- **手动优先**：任何时刻 `Gate` 中发现 `command_.yaw_rate != 0`，立即 `Hold`（如正在 `Moving`）并复位到 `Idle`；摇杆回中且 yaw 停稳后再从 `WaitSettle` 重新开始。手动 `Loading/Slider` 组下 `mode_ok=false`，视觉不碰 yaw。
- 常量统一放 `dart_params.hpp`（`constexpr`）或 `vision_aim.hpp` 内 `constexpr`，与现有风格一致。

### 2. 可在线标定参数（`tunable_params.{hpp,cpp}`，`ParamId` 45..48，避开 5l 的 37..44）

在 `RuntimeParams` 增加 4 个字段，`kParamTable` 按现有格式登记，`ReadField/WriteField` 补齐：

| 名称 | 含义 | 默认 | 范围 |
|---|---|---|---|
| `kVisionYawSign` | 视觉 yaw 正方向 → yaw 轴输出轴的符号（+1/-1） | `+1` | `-1 .. +1`（控制器按 `>=0 ? +1 : -1` 解释） |
| `kVisionYawScale` | 输出轴 rad / 视觉 rad | `2π·kYawRadius/kYawLead ≈ 949.5`（旧 CAD 初值） | `1 .. 5000` |
| `kVisionYawTolerance` | 对准容差（视觉 rad） | `Radians(0.15)` | `0.0005 .. 0.05` |
| `kVisionYawMaxStep` | 单次修正最大视觉误差（rad） | `Radians(5)` | `0.005 .. 0.5` |

- 仅 RAM（现有调参机制），重启恢复默认；标定完成后可把实测值回填到 `dart_params.hpp` 默认值（后续小改）。参数写入门控沿用现有 `CanWriteParams`（手动/无力、无故障、非流程/回零/保持），台架在手动档标定即可；`Aligned/HoldNoTarget` 期间允许改。
- 新增参数会改变 `SchemaHash`，DartStudio 重新握手读取即可，不需要上位机窗口代号改动。

### 3. 适配层接入（`src/hw/launcher_hw.{hpp,cpp}`）

- `LauncherHardware` 持有 `VisionAim vision_aim_;` 与 `VisionAimStatus` 最近状态（供日志/诊断）。
- 在 10 ms 控制块（`ticks_%10==0` 内）取 `now_ms = LibXR::Timebase::GetMilliseconds()` 与 `host_port_.GetVisionSnapshot(now_ms)`，组装 `VisionAimGate`（模式/组、遥控在线、故障、急停、流程忙、yaw 回零/回零中、摇杆输入、软限位 `yaw_.Axis().Minimum()/Maximum()`、当前位置与 `Settled(...)`）。
- 根据返回的 `VisionAimAction`：
  - `SetTarget` → `yaw_.Axis().RampTo(target, kVisionYawSpeed)`，`kVisionYawSpeed = kYawCenterSpeed`（约 17.5 rad/s 输出轴，可后续调入 `dart_params`；用 `RampTo` 限速，不用 `SetTarget` 全速冲击）。
  - `Hold` → `yaw_.Axis().HoldPosition()`（回零后冻结在当前位置）。只在控制器边沿返回一次，避免重复复位环路积分。
- **不修改** `Safety::*`、`FireBlocker`、`SliderMustHold`、`LaunchSequence`、`MatchFlow`、`ModeLogic`、`Aimed()`、`StopMotors()` 语义；`StopMotors()` 已经 `HoldPosition` yaw；无力/故障由 `Gate` 关断，`RampTo` 目标不越软限位。
- 状态日志：状态切换时 `XR_LOG_INFO`/`XR_LOG_WARN` 一条（每条 ≤64 B，如 `Dart vaim st=Aligned err=0.02deg`、`st=AtLimit`、`st=Timeout`、`st=HoldNoTarget`），限频/仅边沿；不改现有 `Dart vis`/`Dart yaw` 行格式。
- 不新增遥测消息、不改 `TelemetryFast`/`TelemetryEvent`/`TelemetryVision` 布局；yaw 目标/位置已在 `TelemetryFast` 实时可见。

### 4. 台架工具与 README

- 新增 `tools/vision_aim_bench.py`（放 `DartLauncher/tools/`，不改视觉组的 `fake_vision.py` 除非必要）：按时间脚本向串口/PTY 发“目标帧持续 ~0.4 s → 对准帧（`state=1, yaw=0, direction=0`）持续 ~1 s”循环，用于静态步进闭环的开环台架标定与回归；支持 `--port`、`--burst-ms`、`--hold-ms`、`--yaw-deg`、`--count`、`--dry-run`。
- `README.md` 增加“视觉 yaw 闭环瞄准”小节：门控条件、步进状态机、参数表、标定与台架步骤、在线/离线/超时/限位行为、与发射 `Aimed()` 的关系（修正期间发射会被现有 `Aimed`/`FireBlocker` 拦下，对准保持后再发）。
- `plans/vision-protocol-v1.1.md` 如需补一句“v1.1 上行语义不变，电控已消费 yaw（5m）”，可选；不改帧格式/下行帧。

### 5. 测试（`test/host_test.cpp` 新增 `TestVisionAim()`）

用纯逻辑控制器 + 手写 yaw 状态序列（无需电机）：

1. 门控关闭（无力/手动非 Aim 组/流程忙/未回零/离线/急停/摇杆非零）→ 无动作、不改目标。
2. `online && has_target`：稳定后等 150 ms、采 3 新帧、按 sign/scale 算目标；`direction==Center` 或 `|yaw|≤tol` → `Aligned` 不动作。
3. `dir_sign_mismatch`、坏帧、无目标、停发 >200 ms → 一次 `Hold`（仅当在 `Moving`），无故障；恢复后重新采样。
4. 软限位：目标超出 `yaw_min/yaw_max` 被夹住并进入 `AtLimit`，不重复顶限位；反向误差可复位。
5. 运动超时 6 s → `Hold` + `Timeout`，无故障；最大 3 轮后保持；重武装需误差/方向变化。
6. 手动摇杆打断：`Moving` 中给 `yaw_rate != 0` → `Hold`；摇杆归零、停稳后恢复。
7. 参数符号/比例/容差/最大步长改变对输出的影响；`RampTo` 限速后 `Settled` 与 `Aligned` 的衔接（可用假 yaw 轴桩）。
8. 日志/诊断不改变既有 `TestFiveK()` 等断言。

---

## 三、阶段划分与改动文件清单

| 阶段 | 文件 | 改动内容 |
|---|---|---|
| 1 纯逻辑 | 新增 `src/vision_aim.hpp/.cpp`；`src/dart_params.hpp`（常数/默认值）；`test/host_test.cpp` | `VisionAim` 状态机、门控输入/边沿动作、日志状态名；`TestVisionAim()` |
| 2 调参 | `src/tunable_params.hpp/.cpp` | `ParamId` 45..48 与 `RuntimeParams` 4 字段；范围/默认/`ReadField/WriteField`；schema 自动变化 |
| 3 适配 | `src/hw/launcher_hw.hpp/.cpp` | 成员与每 10 ms 拍读取 `GetVisionSnapshot`、门控组装、`RampTo`/`HoldPosition`、边沿日志 |
| 4 工具/文档 | 新增 `tools/vision_aim_bench.py`；`README.md` | 台架发帧脚本；视觉瞄准说明与标定步骤 |

不改：`src/vision_frame.*`、`src/host_protocol.*`、`src/hw/host_port.*`、`src/safety.*`、`src/match_flow.*`、`src/mode_logic.*`、`src/launch_sequence.*`、`src/yaw_geometry.*`、`User/RobotConfig/artisans_dart.yaml`、`User/xrobot_main.hpp`、`xrobot.lock`、`tools/dart_studio/`、`tools/fake_vision.py`。

---

## 四、验收标准

1. **主机测试**：`host_test.exe` PASS（含新增 `TestVisionAim()` 全部条目）；纯逻辑依赖检查（`src/*.hpp,*.cpp` 无 LibXR/HAL/FreeRTOS 头、无 `#define`）零输出。
2. **固件构建**：`cmake --build --preset debug -j 1` 零错、模块零新警告；确认 `app_main.cpp.obj` 及改动对象重编（`VisionAim` 成员会改 `sizeof(DartLauncher)`）；记录 RAM/FLASH 与 `DevC.elf` SHA-256；`reviewer` 独立审查 `APPROVED`。
3. **台架（假视觉）**：
   - 手动档、瞄准组：先用 `vision_aim_bench.py` 发 `yaw=+2.5°、direction=1` 的 0.4 s 突发后接 `direction=0` 保持帧；确认 yaw 只走一步、方向/增量与 `sign*scale` 一致、`Dart vaim` 状态按 `WaitSettle→Sampling→Moving→Aligned` 变化；用 `Dart yaw`/DartStudio 的 `yaw_pos` 量实际步长标定 `scale` 与 `sign`。
   - 发 `state=0`、停发 >200 ms、注入坏 CRC/符号矛盾：yaw 保持不继续动，无 `fault=`，`VIS` 显示离线，恢复后重新采样。
   - 目标超过软限位：停在限位内并进入 `AtLimit`，不反复顶限位。
   - 手动档其他组（滑块/装弹）与自动流程执行中：发目标帧 yaw 不动。
   - 手动瞄准组摇杆打杆：摇杆优先，松手停稳后视觉恢复。
4. **实车联调（后续）**：BIAO `always` 模式经 bridge/PTY 接入真实视觉，核对视觉 `[TX]` 的 yaw/方向与 `Dart vis`、`yaw_target/yaw_pos` 一致；对真实目标验证修正方向、步长、对准停止与离线保持。
5. 全程不触发新增 `SafetyFault`；发射流程的 `Aimed`/`FireBlocker` 行为保持不变。

---

## 五、风险点与需人工确认处

1. **方向与比例未标定（最大不确定项）**：视觉 yaw“左正（逆时针）”与固件 yaw 轴输出轴 rad 的符号、比例均无实车数据；默认 `scale=949.5` 来自旧 CAD 几何（`R=0.6045`），与 4j 实测 `span=43.375 rev` 的换算关系未核对。本任务以 `kVisionYawSign/kVisionYawScale` 在线参数 + 台架/实车标定解决；标定前**不要**在自动档对着真实视觉跑。需现场/台架确认标定流程与安全边界。
2. **`direction==0` 停止策略的精度**：BIAO 在 ±2° 内且稳定 1 s 才发 `direction=0`；按要求 `direction==0` 即停止调整，可能留下最多约 2° 残差，而 25 m 小装甲命中约需 0.15°。A 版严格按交接实现（`direction==0` 或 `|yaw|≤0.15°` 都算对准停止）；若考核需要更细，请与视觉组确认 BIAO 死区或改为“只按 `|yaw|≤tolerance` 停止、`direction` 仅作诊断/粗对准”，改动很小但需明确口径。
3. **相机安装与目标运动**：视觉 `yaw` 是相对拍照瞬间的增量；本方案假设**静态目标 + 相机随发射架一起转或视觉每帧按当前图像重新计算误差**，采用“停稳→等 150 ms→采 3 帧→走一步→再停稳复核”的步进闭环，不追运动目标。若相机固定在底座且目标移动，行为需另行评估。
4. **手动瞄准组视觉自动动 yaw 是否可接受**：交接明确允许手动/自动；手动只有“瞄准组”启用，摇杆优先。操作手需知道看到目标时 yaw 会自动微调；若希望手动完全不让视觉动 yaw，请确认（改门控一行）。
5. **调参仅 RAM**：标定值重启丢失；标定稳定后需回填 `dart_params.hpp` 默认值并重新构建（本任务可先交付可调参 + 台架步骤，实车标定后回填）。是否需要立即把标定值写入 Flash/持久化不在本轮范围。
6. **无下行帧**：bridge/Pty 不回写 `0x5A`，BIAO 收不到 C 板 yaw 反馈（视觉组说明开环不依赖）；本任务不实现下行协议。
7. **发射与瞄准的时序**：视觉修正过程中 yaw 未 `Settled` 时，现有 `Aimed()`/`FireBlocker` 会拦下发射；这是现有安全规则，不修改。若比赛流程要求发射前必然对准，可在后续任务把“视觉对准完成”作为瞄准步骤条件，不在本轮。
8. **5l 参数号冲突**：5l 定稿保留 `ParamId 37..44`；本任务使用 45..48，互不冲突。若 5l 实施时调整参数号，需同步复核。

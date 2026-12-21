# 任务 5m 视觉驱动 yaw 瞄准 B 版方案（planner）

- **作者**：任务 5m planner（B 版，独立设计，未读取 A 版方案）
- **日期**：2026-12-19
- **目标工作副本**：`C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher`（分支 `snapshot/local-working-copy`，基线 HEAD `c0efe56`，工作区干净；不运行 `xrobot setup` / `xrobot gen`）
- **状态**：待合稿

---

## 1. 任务目标、范围与明确不做的事

### 1.1 目标

在 5k 只读视觉接入基础上，让视觉真正参与 yaw 轴瞄准：

1. 仅在允许的控制状态（手动/自动、遥控在线或比赛接管、无故障、无极停、yaw 已回零且不在回零）读取 `host_port_.GetVisionSnapshot(now_ms)`；
2. 当视觉 `online && has_target` 且帧可用时，把视觉增量 `yaw_rad` 按标定后的“有符号换算系数”换算成 yaw 输出轴目标增量，左正右负对齐现有 yaw 行程坐标；
3. 只在 yaw 停稳、再等过视觉处理/传输延迟后，取连续多帧求平均，再决定是否修正目标；转完重新观察、复核，直到容差内或停止条件；
4. `direction==0`（BIAO 稳定对准 1 s 后发出）时停止调整并保持；视觉离线/无目标时保持原目标不动；符号矛盾帧不参与控制、不触发故障；
5. 始终受现有 yaw 软限位（`MotorAxis::Minimum()/Maximum()`，含 4j 实学行程中点、±span/2−end_margin）和 `SliderMustHold` 等安全机制约束；视觉状态本身永远不产生 `SafetyFault`、不阻塞也不触发发射或任何流程。

### 1.2 范围

- 新增纯逻辑视觉瞄准状态机 `src/vision_aim.{hpp,cpp}`，主机可测；
- 新增 2 项 RAM 在线可调参数（`ParamId 45/46`），默认增益 0 = 未标定不驱动；
- 在 `LauncherHardware::Tick` 的 10 ms 控制节拍中接入并复用现有 `SetYaw()` / `MotorAxis` 软限位；
- 新增稀疏状态日志（≤64 B）、主机测试与 README 说明；
- 台架标定/验证步骤（复用现有 `fake_vision.py` 与 DartStudio，不新增工具）。

### 1.3 明确不做

- 不改 16 B `0xA5` 上行帧格式、不改 `TelemetryVision 0x12` / `TelemetryFast` / `TelemetryEvent` 长度与布局；
- 不改 `Safety` / `FireBlocker` / `FirePreparationBlocker` / `SliderMustHold` / `LockOpenAllowed` / `LaunchSequence` / `MatchFlow` / `ModeLogic` / `MotorAxis` 任何通用逻辑；视觉不参与安全判定，不触发故障；
- 不把“视觉偏差在容差内”并入 `LaunchedHardware::Aimed()` 或发射门控（发射前复核只决定是否继续修正 yaw 目标；若要求视觉未复核就不许发，必须另立修改安全门控/流程的任务）；
- 不实现视觉离线/无目标自动回中（安全默认是保持当前目标，避免无目标时自行转动；回中需操作手手动或后续另行定义）；
- 不改 `YawGeometry`（旧 CAD 几何不接入控制链路，4j 已确认 `SetYaw` 是行程坐标而非航向角），不改 CAN/BSP/YAML/`xrobot.lock`；
- 不改 DartStudio 前端（参数列表按 `ParamInfo 0x25` 动态生成）；不改 `tools/fake_vision.py`；
- 不实现视觉下行反馈帧（协议 v2.0 草案，不在本任务）；不做目标距离/`distance_mode` 处理；不按 `timestamp_ms` 做跨设备时间补偿；
- 不 push、不开 PR；不读取 A 版方案。

---

## 2. 现有代码调研结论（关键文件/行号/接口事实）

以下均为目标工作副本实读结果：

| 主题 | 事实与位置 |
|---|---|
| 视觉帧与快照 | `src/vision_frame.hpp:9-14`：`kVisionTimeoutMs=200`、`kVisionYawAbsLimit=π+1e-4`、`kVisionDirDeadbandRad=2°`；`:28-37` `VisionSnapshot{online,ever_seen,has_target,dir_sign_mismatch,frame{yaw_rad,direction,t_offset_ms,timestamp_ms,...},age_ms,rx_ok,rx_invalid}`；`:45-50` `VisionTracker`。`src/vision_frame.cpp:88-105`：`online = elapsed<=200`，`has_target=online&&state==1`，`dir_sign_mismatch` 按 ±2° 判方向符号；`OnRawFrame` 仅合法帧递增 `rx_ok`。 |
| 线程安全快照 | `src/hw/host_port.hpp:32-33,46-47`；`src/hw/host_port.cpp:72-75` `GetVisionSnapshot(now_ms)` 加 `vision_mutex_` 返回 `Snapshot`；`:310-316` 收到 `Result::Vision` 后 `vision_tracker_.OnRawFrame(bytes, now_ms)`；`:380-405` 另发 `TelemetryVision`（100 ms 心跳/新帧 ≥50 ms，最高 20 Hz）。 |
| 视觉状态注入 | `src/hw/launcher_hw.cpp:722-725` `PublishHostSnapshot` 置 `safety_flags` bit8/bit9；`:1038-1049` `OnMonitor()` 的 `Dart vis` 行只读显示。 |
| yaw 轴配置 | `src/dart_params.hpp:17-23,112-114`：`kM2006Ratio=36`、`kEncoderRange=8192`、`kYawLead=0.004`、`kYawRadius=0.6045`、`kYawMax=Radians(12)`、`kYawTravel=0.310`；`kYawTolerance=0.05*2π`（输出轴 rad，约 0.05 rev）、`kYawVelocityTolerance=0.1*2π`（输出轴 rad/s）；`src/hw/launcher_hw.cpp:106-126` `YawConfig()`：`counts_per_unit = 36*8192/(2π)`，单位输出轴 rad，`home_direction=-1`，`dual_end_home=true`，`hold_on_release=true`，`end_margin=2π`（1 rev）。 |
| 4j 软限位 | `src/motor_axis.cpp:505-579` 双端寻端/回中；`:527` 中点 `offset_`，`:526` `span_`；`src/motor_axis.hpp:116-117`：`Minimum()=-span/2+end_margin`，`Maximum()=span/2-end_margin`（`boundaries_valid_` 为真时），否则用配置的 `±kYawMaxSpan`。`SetTarget()` `src/motor_axis.cpp:16-26` 按 `Minimum()/Maximum()` 做 `Clamp`，`SetTarget` 为阶跃目标（无限速斜坡）。 |
| 到位判定 | `src/motor_axis.cpp:192-195` `Settled(tol, vt) = active_ && !holding_ && feedback_valid_ && |Position-end_|<tol && |Velocity|<vt`；`src/hw/launcher_hw.cpp:1281-1285` `Aimed()` 用 `yaw_.Axis().Settled(kYawTolerance,kYawVelocityTolerance)`；`safety.cpp:69-80` `FireBlocker` 检查 `s.aimed`；`launch_sequence.cpp:64,346-358,738-739` 发射流程“瞄准：等 yaw / pitch 到位”只等 `io_.Aimed()`。 |
| yaw 手动/保持 | `src/mode_logic.cpp:45-64` 手动瞄准组左摇杆横轴 `yaw_rate = x*kManualYawSpeed`；`src/hw/launcher_hw.cpp:553` 仅 `mode==Manual && !sequence_.Busy()` 调 `Manual()`；`:1174-1176` 非回零时 `yaw_.Axis().Jog(command.yaw_rate)`；`hold_on_release=true` 下 `Jog(0)` 首次调用 `HoldPosition()` 把目标设为当前位置（`motor_axis.cpp:76-82,88-122`），之后 `Jog(0)` 不再改写目标；手动组切换/离开手动会 `StopMotors`（`launcher_hw.cpp:377-382,1333-1349`），`StopMotors` 对 yaw 调 `HoldPosition()`。 |
| 10 ms 控制节拍 | `src/hw/launcher_hw.cpp:284-333` 每 1 ms `Tick` 刷新反馈/安全/状态并 `Compute`；`:335` 每 10 拍进入模式/流程块；`:336` `command_=mode_.Update(...)`；`:353` `match_.Update(...)`；`:384` `ProcessHostActuators()`；`:385-554` `if (state_.fault==None)` 处理流程请求与 `Manual()`；`:555-556` `sequence_.Tick`；`:558-566` `CommitParams` 应用 `active_params_`；`:569` `UpdateBuzzer`；`:571-583` `Gate` 输出。 |
| 比赛接管 | `src/match_flow.cpp:39-50` `Takeover()` 置 `match_override=true`、`mode=estop_||!kAutoEnabled?Powerless:Automatic`、清摇杆速率；`match_flow.cpp:7` `RemoteOptional` 在比赛中/结算中允许遥控离线；`:98-118` 比赛中闸门全开就自动 `fire=true`。 |
| 参数表 | `src/tunable_params.hpp:12-52` 当前 `ParamId 1..36`；`:63-75` `RuntimeParams`；`tunable_params.cpp:7-55` 参数表；`:79-88` `CanWriteParams` 仅 `Powerless/Manual`、非 `Latched`、无故障、非 busy/homing/cocking/decocking/slider_must_hold；`:104-124` 表容量由数组长度决定。`src/hw/host_port.cpp:127-148` `ParamList` 用 `std::array<float,48>` 且 `i<48`，当前 36 项；5l 定稿占用 `37..44`（未实施），本任务用 `45..46` 共 38 项（若 5l 实施后也仅 46 项，仍 ≤48）。 |
| 可复用方法 | `src/hw/launcher_hw.cpp:1279` `SetYaw(double){ yaw_.Axis().SetTarget(angle); }` 当前无流程调用；`LauncherHardware` 已有 `active_params_`（`:102`）和参数版本号 `applied_params_version_`（`:103`）。 |
| 监控/日志打印 | `XR_LOG_INFO/WARN` 单条 ≤64 B（handoff 代码规范）；`OnMonitor` 每行 `LibXR::STDIO::Printf` 之间隔 20 ms。 |
| 5k 台架工具 | `tools/fake_vision.py`：`--port/--fps/--send-mode always|detected/--wave fixed|sweep|toggle/--yaw-deg/--t-offset/--inject-noise/--count`，运行期按键 `s` 有/无目标、`[`/`]` 步进 yaw 0.5°、`p` 暂停（离线）、`e` 坏 CRC、`n` 噪声；`--dry-run` 不出串口。 |
| 现有视觉语义 | `plans/vision-protocol-v1.1.md:58-68`：`yaw` 是每帧独立的“当前应转多少”增量角，>0 向左/逆时针；`direction=0/1/2` 仅用于符号核对；`timestamp_ms` 不可跨设备对齐，`t_offset` 是视觉处理/补偿 ms；`always` 模式无目标也发 `state=0` 心跳；`age_ms>200` 离线。`rules-2027-dart.md:183-186`：25 m 命中约 0.15°，`direction` ±2° 太粗；停稳后等 100~150 ms、取连续几帧平均、按当前 yaw+增量设目标、转完再看一次；离线/无目标处理待定。 |
| 关键数值估算 | 导程 4 mm/输出圈、旧几何 `s=R sinψ`、`R=0.6045 m`：中心处视觉 rad / 输出 rad ≈ `(0.004/(2π))/0.6045` = `0.0010532`，即 **1 视觉 rad ≈ 949.5 输出轴 rad（≈151 输出圈）**；4j 实测 `span=43.375 rev` → 滑台总程 173.5 mm，半程 ±86.75 mm → 旧几何下视觉可达约 ±8.25°，现有软限位半程 ±21.69 输出圈（±136.3 输出 rad）比几何 12°（±125.7 mm）更紧；非线性到极限约 1%（cos 8.25°），闭环迭代可吸收。`kYawTolerance=0.05 rev` 对应滑台 0.2 mm ≈ 视觉 0.019°，可见 `Settled` 的 yaw 位置阈值比 0.15° 视觉精度更严。 |

---

## 3. B 版设计

### 3.1 总体思路

- 视觉 `yaw` 是“相对于当前炮筒朝向、本轮应转多少”的增量，且 v1.1 没有电控→视觉反馈；因此本设计按**相机/视觉随 yaw 平台一起转动**的闭环语义工作：每轮修正后重新拍照，视觉报出剩余偏差，属于逐次收敛的闭环，不是把每帧增量直接累加。
- 控制循环只为**一轮瞄准**（yaw 停稳 → 等延迟 → 多帧平均 → 决定）动作一次，且每次动作目标由**当前目标 + 有符号增益 × 限幅后的平均增量**得到；不逐帧积分，不做抗饱和积分器，从结构上避免抖动、旧帧叠加和积分饱和。
- 未标定（增益 0）时不驱动 yaw，这是视觉符号/比例未知时的安全默认；标定完成前只做读数、日志和主机/台架验证。

### 3.2 新增纯逻辑模块 `src/vision_aim.{hpp,cpp}`

不依赖 LibXR/HAL/FreeRTOS，C++17 主机可测，固定容量无动态分配。

**状态与接口（建议实现形态）：**

```cpp
// src/vision_aim.hpp
namespace dart {
enum class VisionAimState : std::uint8_t { Disabled, WaitSettle, WaitDelay, Collect, Hold };

struct VisionAimInput {
    VisionSnapshot vision{};   // 最新快照（含 online/has_target/dir_sign_mismatch/frame/rx_ok/t_offset_ms）
    std::uint32_t now_ms = 0;  // C 板单调毫秒，回绕用无符号差值
    bool allow = false;        // 外部门控汇总（见 3.3）
    bool yaw_settled = false;  // LauncherHardware 用 MotorAxis::Settled(kYawTolerance,kYawVelocityTolerance)
    double yaw_target = 0;     // 当前 MotorAxis 目标（输出轴 rad）
    double yaw_min = 0;        // MotorAxis::Minimum()
    double yaw_max = 0;        // MotorAxis::Maximum()
    double gain = 0;           // RuntimeParams.vision_yaw_gain（有符号，输出轴 rad / 视觉 rad）
    double tolerance = 0;      // RuntimeParams.vision_aim_tolerance（视觉 rad）
};

struct VisionAimOutput {
    bool set_target = false;   // 为真时调用方仅执行一次 yaw SetTarget(target_rad)
    double target_rad = 0;
    VisionAimState state = VisionAimState::Disabled;
    bool aligned = false;      // 仅信息/日志，不参与安全与发射门控
};

class VisionAim {
public:
    VisionAimOutput Update(const VisionAimInput &in);
    void Reset();
    VisionAimState State() const { return state_; }
    bool Aligned() const { return aligned_; }
private:
    // 状态、帧窗累计、计时、moves_、give_up_ 等固定标量成员
};
}
```

**状态机（5 个状态，转换与动作）：**

| 状态 | 进入/行为 | 离开 |
|---|---|---|
| `Disabled` | `allow==false` 时由 `Reset()` 进入；清帧窗、计时、`moves_`、`aligned_`、`give_up_`，**不改 yaw 目标** | `allow==true` → `WaitSettle` |
| `WaitSettle` | 检查 `yaw_settled`；不 settled 则清稳定计时；连续稳定 ≥ `kVisionAimSettleStableMs=100 ms` 后记录 `delay_start=now`、计算 `delay_ms=Clamp(vis.frame.t_offset_ms + 50, 100, 400)`，进入 `WaitDelay` | 稳定计时满足；或未停稳持续 ≥ `kVisionAimSettleTimeoutMs=3000 ms` → `Hold` 且 `give_up_=true` |
| `WaitDelay` | 等待 `now - delay_start >= delay_ms`（确保稳定后新到的帧是在停稳后拍摄；`t_offset` 指导延迟但不做跨设备时钟对齐）；期间若 `yaw_settled==false` 回 `WaitSettle` | 延时至 → `Collect`（清帧窗） |
| `Collect` | 只统计**新到合法目标帧**：以 `snapshot.rx_ok` 变化识别新帧；`!online || !has_target || dir_sign_mismatch` 时清空帧窗并继续等；收集 `kVisionAimFrames=3` 帧（首帧到最后 ≤ `kVisionAimCollectTimeoutMs=600 ms`，超时重来），求算术平均 `avg`；窗口完成即按下方“决策”执行 | 有 3 帧有效目标帧 → 决策后转 `WaitSettle`（动作）或 `Hold`（不动作） |
| `Hold` | 保持当前 yaw 目标不动；继续用同样的 3 帧窗口监视（仅新帧、无目标/离线/符号矛盾清窗）。窗完成时：`aligned_ = (|avg|<=tolerance && direction==Center)`；若 `|avg|<=tolerance` 则清 `moves_` 并保持（含方向尚未到 0 时只等不动）；若 `|avg|>tolerance` 但不大于再捕获阈值或 `gain==0` 或 `give_up_`，保持不动 | `aligned` 变化；或 `gain!=0 && !give_up_ && |avg|>kVisionAimReacquireRad=Radians(0.30)` → 清 `moves_`、`aligned_`，回 `WaitSettle` 重新走“停稳→延迟→采样→决策”（下一次目标变化后的重新瞄准） |

**`Collect` 窗口完成后的决策：**

1. 若 `|avg| <= tolerance`：
   - `direction==Center(0)`：`aligned_=true`，`moves_=0`，`give_up_=false`，进 `Hold`，**不写目标**；
   - 否则（理论只在数据不一致/方向尚未稳定时出现）：`aligned_=false`，进 `Hold`，**不写目标**，等待方向变 0 或下一次再捕获。
2. 若 `|avg| > tolerance`：
   - 若 `gain == 0`（未标定）：`aligned_=false`，进 `Hold`，不写目标；`Hold` 因 `gain==0` 不会自行再捕获，直到参数版本变化/门控复位后重新开始；
   - 若 `moves_ >= kVisionAimMaxMoves=3`：`aligned_=false`，进 `Hold` 并置 `give_up_=true`，不写目标；
   - 否则计算：
     - `step = Clamp(avg, -kVisionAimMaxStepRad, +kVisionAimMaxStepRad)`，`kVisionAimMaxStepRad=Radians(3.0)`（单次最多按 3° 视觉误差换算，防单帧异常把目标一步推到极限；3 次可覆盖 ±9°，大于旧几何可达 ±8.25°）；
     - `desired = Clamp(yaw_target + gain*step, yaw_min, yaw_max)`；
     - 若 `|desired - yaw_target| < 1e-6 rad`（已在软限位且同向，防“限位死顶”/反复重设同一目标）：`aligned_=false`，`give_up_=true`，进 `Hold`，**不写目标**；
     - 否则输出一次 `set_target=true, target_rad=desired`，`moves_++`，`aligned_=false`，进 `WaitSettle`。

**方向/停止口径（有意的设计选择）：**

- `direction` 只做核对与“允许判为到位”的条件，绝不触发故障；`dir_sign_mismatch` 帧不参与平均，不清任何故障，仅等价于“本帧不可用于控制”。
- 由于 BIAO 的 `direction==0` 只在 ±2° 内、稳定 1 s 后发出，而 25 m 命中要求约 0.15°，固件不能一看到 `direction==0` 就停在当前（可能还差 2°）。B 版口径：**`direction==0` 且 `|avg|<=tolerance` 才判为 `aligned` 并保持；`direction==0` 但 `|avg|>tolerance` 时仍继续用 `yaw` 精调**；`direction==0` 且 `tolerance<|avg|<=再捕获阈值(0.30°)` 时保持不动（滞环防抖，不判 `aligned`）。这一口径与“`direction==0` 时停止调整/保持”的字面表述有冲突，见第 6 节一句话问题。

**防抖/防旧帧/防饱和/防限位死顶的具体机制：**

- 旧帧：只在 `Settled` 连续稳定 100 ms 后开始计时；再等 `Clamp(t_offset+50,100,400)` ms；只收 `rx_ok` 变化的新帧；3 帧时限 600 ms；超时/离线/丢目标/符号矛盾一律清窗。
- 抖动：整轮动作只发一次 `SetTarget`；回到 `WaitSettle` 后才重新采样；`Hold` 内有 0.30° 再捕获滞环；窗口内 `|avg|<=tolerance` 不动作；不逐帧追加增量。
- 积分饱和：没有积分器；每次目标都是 `当前目标 + 有符号增益 × 限幅后的平均残差`，误差不会跨轮累积；状态机无“目标 += 每帧 yaw”路径。
- 限位死顶：外圈 `Clamp(..., yaw_min, yaw_max)`（`yaw_min/max` 来自实学行程）；目标不变时不再下发；单次 yaw 增量封顶 3° 视觉；连续 3 次仍未收敛/不动作即 `give_up_` 保持，不超时故障。
- 不阻塞：状态机没有返回值能导致 `SafetyFault`、`Fail()` 或流程取消；唯一对外动作是可选的一次 `SetYaw`。

**模块建议常量（放 `src/dart_params.hpp`，`constexpr`）：**

| 常量 | 建议值 | 说明 |
|---|---|---|
| `kVisionYawGain` | `0.0` | 有符号增益默认值（输出轴 rad / 视觉 rad）；0 = 未标定不驱动；旧几何中心参考值约 `+949.5`，符号/实际比例现场标定后回写 |
| `kVisionAimTolerance` | `Radians(0.15)`（≈0.002618 rad） | 默认到位/停止精调容差，取 25 m 命中约需 0.15° |
| `kVisionAimReacquireRad` | `Radians(0.30)` | 已到位后目标变化再捕获阈值（约 2×容差，滞环） |
| `kVisionAimMaxStepRad` | `Radians(3.0)` | 单次修正按视觉角限幅 |
| `kVisionAimFrames` | `3` | 每轮平均帧数（30 Hz 下约 100 ms；最低 15 Hz 下约 200 ms） |
| `kVisionAimSettleStableMs` | `100` | `Settled` 连续保持时间 |
| `kVisionAimLatencyMarginMs` | `50` | 延迟在 `t_offset` 之上留的传输/调度余量 |
| `kVisionAimMinDelayMs` / `kVisionAimMaxDelayMs` | `100` / `400` | 延迟夹紧范围（t_offset=100 → 150 ms；异常大端 t_offset 不会无限等） |
| `kVisionAimCollectTimeoutMs` | `600` | 3 帧采集超时 |
| `kVisionAimSettleTimeoutMs` | `3000` | 等停稳超时 |
| `kVisionAimMaxMoves` | `3` | 单轮瞄准最多自动修正次数 |

**日志（稀疏、≤64 B）：** 仅在状态边沿写 `XR_LOG_INFO`：
- 首次因 `gain==0` 进入 `Hold` 且之前有目标/误差时：`视觉瞄准: 未标定 增益=0`；
- 判为 `aligned`：`视觉瞄准: 到位 yaw=%.2fdeg`；
- `give_up_`（限位/未停稳/超最大次数）：`视觉瞄准: 停止 %.2fdeg`（或分别短句，避免超 64 B）。
不修改 `Dart vis` 行、不新增遥测字段（DartStudio 已能通过 `yaw_target/yaw_pos/yaw_vel` 观察目标变化）。

### 3.3 换算参数与标定策略

- **2 项在线可调参数（`ParamId 45/46`，落在 5l 的 `37..44` 之后、现有 `ParamList` 48 槽以内；5l 实施后总数 46 仍 ≤48）**：

| ParamId | 枚举名 | 名称 | 默认值 | 范围 | `clamp_on_oob` | 说明 |
|---:|---|---|---|---|---|---|
| 45 | `VisionYawGain` | `kVisionYawGain` | `0.0f` | `-3000.0f .. 3000.0f` | `true` | 有符号换算系数：输出轴 rad / 视觉 rad；正负号编码“视觉左正（逆时针）对应 yaw 输出轴增加还是减少”；0 = 未标定不驱动 |
| 46 | `VisionAimTolerance` | `kVisionAimTolerance` | `static_cast<float>(Radians(0.15))` | `0.0005f .. 0.0175f`（约 0.03°..1°） | `true` | 到位/停止精调容差（视觉 rad）；`Latex` 不设 |

- **不做 `VisionAimDelayMs` 在线参数**：延迟直接由每帧 `t_offset_ms` 加余量并夹紧，避免两个来源不一致；`t_offset` 异常大端（如 25600）会被夹到 400 ms，恢复后自然正常。
- **`RuntimeParams` 新增字段** `vision_yaw_gain`、`vision_aim_tolerance`（默认取上述常量）；`ReadField/WriteField` 双向；`ResetAll` 恢复默认；`SchemaHash()` 自动变化，DartStudio 按新 `ParamInfo` 动态显示（无需改前端）。
- **参数生效**：`LauncherHardware` 的 `CommitParams` 成功后（`:558-566`）新值写入 `active_params_`；若 `applied_params_version_` 变化，同时调用 `vision_aim_.Reset()`，使“增益从 0 改为标定值”能立即重新开始一轮瞄准（否则 `give_up_` 会卡住）。
- **为什么默认增益 0**：视觉左正与 yaw 输出轴符号/比例从未标定；若默认非零且符号反了，闭环每轮把目标推离目标直至限位。0 默认保证不标定就不动，且不新增布尔开关。**代价**：当前调参仅 RAM，重启后增益回到 0；因此标定完成后需按阶段 5 把实测值回写 `dart_params.hpp` 的 `kVisionYawGain` 默认常量并重新构建（否则每次上电都要 DartStudio 在线改参，比赛时不可接受）。
- **标定方法（台架，见 4.3 步骤）**：设固定视觉目标，记录 yaw 输出轴位置 `P0`、视觉 `yaw=V0`；手动点动 yaw 一段已知 `ΔP`（建议 2~4 输出圈即 0.013~0.026 rad 视觉，信噪比足够且远在 ±21 圈内），停稳并等过延迟后读 `V1`。按模型 `V=目标方位−当前方位`、`P=m·θ` 可得 `gain = -ΔP / ΔV`（有符号；旧几何中心理论值约 949.5，正号表示输出轴正方向即物理向左/逆时针）。用 DartStudio 在线调参写 `ParamId 45`（`CanWriteParams` 只在 Powerless/Manual、未锁住、无故障、流程空闲时允许，故台架应在手动、锁定状态非 `Latched` 下写）。随后从小增益/小角度开始验证方向，再设全量程值。

### 3.4 `LauncherHardware` 接入点与门控

**新增成员**：`VisionAim vision_aim_;`（`launcher_hw.hpp`）；**新增私有方法** `void UpdateVisionAim();`（或带 `now_ms`）。

**`Tick` 接入位置**：在 10 ms 块的 `if (state_.fault == SafetyFault::None) { ... }` **之后**、`if (sequence_.Busy()) { sequence_.Tick(...); }` **之前**调用 `UpdateVisionAim();`（`launcher_hw.cpp:554` 与 `:555` 之间）。理由：

- 此时 `command_`（含 `match_.Update` 改写）和 `ProcessHostActuators`、`Manual()` 都已更新，且故障/无力状态下即使跳过请求块也会调用到，能让模块在 `allow==false` 时可靠 `Reset()`；
- `Manual()` 在同一 10 ms 块中先执行：摇杆回中那拍先由 `Jog(0)` 做一次 `HoldPosition()`，随后视觉模块可立刻 `SetTarget`，不会被下一次 `Jog(0)` 覆写（`SetTarget` 后 `jogging_=false, active_=true`，`Jog(0)` 直接返回 true 而不改目标）；
- 视觉模块只写 yaw 目标，不改变 `sequence_.Busy()`、不改变流程状态；`sequence_.Tick` 在同一拍稍后读取 `Aimed()` 时，位置反馈尚未因新目标改变（正常）。

**`UpdateVisionAim()` 的逻辑：**

```cpp
const std::uint32_t now_ms = LibXR::Timebase::GetMilliseconds();
const VisionSnapshot vis = host_port_.GetVisionSnapshot(now_ms);
const bool manual = command_.mode == Mode::Manual;
const bool automatic = command_.mode == Mode::Automatic;
const bool homing = Homing(yaw_.Axis());
const bool allow = kYawInstalled && yaw_.Axis().Homed() && !homing &&
    (manual || automatic) && state_.fault == SafetyFault::None && !command_.estop &&
    (state_.remote_online || command_.match_override) && !command_.leave_manual &&
    (automatic || (command_.group == ManualGroup::Aim && command_.yaw_rate == 0.0 && !sequence_.Busy()));
VisionAimInput in{};
in.vision = vis;
in.now_ms = now_ms;
in.allow = allow;
in.yaw_settled = yaw_.Axis().Settled(kYawTolerance, kYawVelocityTolerance);
in.yaw_target = yaw_.Axis().Target();
in.yaw_min = yaw_.Axis().Minimum();
in.yaw_max = yaw_.Axis().Maximum();
in.gain = active_params_.vision_yaw_gain;
in.tolerance = active_params_.vision_aim_tolerance;
const VisionAimOutput out = vision_aim_.Update(in);
if (out.set_target) { SetYaw(out.target_rad); }   // 复用现有 SetYaw → MotorAxis::SetTarget（软限位 Clamp）
// 状态边沿日志（≤64 B）
```

（`in.vision` 传值或 const 引用均可；`HostPort::GetVisionSnapshot` 在 `PublishHostSnapshot` 已每 10 ms 调用，额外一次 100 Hz 加锁无新增量级问题。）

**各场景行为表：**

| 场景 | 视觉模块/门控行为 |
|---|---|
| 手动，左拨杆上（Aim 组），摇杆未推 | `allow=true`：停稳后按延迟+3 帧平均闭环修正；`yaw_rate!=0` 时 `allow=false` 立即 Reset、不写目标，由摇杆 `Jog` 接管；松手回 0 后 `Manual()` 先 `HoldPosition`，下一拍视觉重新开始“停稳→延迟→采样” |
| 手动，左拨杆中/下（Slider/Loading 组） | `allow=false`（仅 Aim 组驱动），视觉挂起；yaw 由 `Manual()` 的 `Jog(0)` 保持原位，不自动动作 |
| 自动，流程空闲 | `allow=true`：持续预瞄，目标变化超过再捕获阈值后重新采样修正 |
| 自动，流程忙（含 `Aim` 步、上膛/换弹/退膛/取镖） | `allow=true`：视觉仍可在停稳后更新 yaw 目标，为 `Aim` 步提供最新目标，并支持下一发前重新瞄准；不改流程时序、不额外打开其他轴。发射门控仍是现有 `Aimed()`/`FireBlocker`，视觉未收敛不会造成故障或阻断（仅可能按已下发目标到位即发，见 5 风险） |
| 无力 / 故障 / 离开手动拍 / 急停 `command_.estop` | `allow=false` → `Reset()`，不改目标；既有 `StopMotors`/故障保持继续按原安全规则处理 yaw（`HoldPosition` 或 `Stop`）；视觉从不产生故障 |
| 视觉离线 / `state=0` 无目标 | 不动作，保持当前目标（不自动回中）；正在采集的帧窗清空；恢复 `online && has_target` 后从停稳/延迟重新采样；既有 `age>200 ms` 判离线不变 |
| 符号矛盾 `dir_sign_mismatch` | 该帧不参与平均/不触发修正；只读诊断，不故障；若持续存在则 yaw 保持 |
| 比赛接管 `match_override=true` 且遥控在线 | `mode=Automatic`、`estop=false`、无故障 → `allow=true`；仍受软限位/回零/急停约束，视觉不参与比赛安全判定 |
| 比赛接管且遥控离线（`RemoteOptional`） | 本方案默认 `allow=true`（`match_override` 例外放行），否则比赛自动发射时无法用视觉；如认为应严格“遥控必须在线”可由合稿定；已列确认项 |
| yaw 未回零 / 正在双端回零 | `allow=false`；不干扰 `StartHome`/`Jog` 回零；回零完成后下一拍开始 |
| 软限位边界 / 目标已在极限 | 目标 `Clamp` 到 `[Minimum,Maximum]`；若计算目标与当前目标相同（同向顶限）则不写目标并 `give_up_`，避免反复推同一极限；反向误差仍可在门控复位/参数版本变化后恢复 |
| 比赛/流程中 `SetYaw` 被外部调用？ | 当前除本模块外无调用；`SetYaw` 仍只是 `SetTarget`，软限位在 `MotorAxis` 内，无额外旁路 |
| 参数写入 | 仅 `CanWriteParams` 允许状态；写入并切换后 `applied_params_version_` 变化触发 `vision_aim_.Reset()`，新参数下一拍生效 |

### 3.5 遥测、日志与上位机

- **遥测**：不改 `TelemetryVision 0x12`（26 B）、`TelemetryFast`（103 B，`safety_flags` bit8/bit9 语义不变）、`TelemetryEvent`（50 B）；不新增消息。
- **日志**：仅 3 条稀疏状态边沿 `XR_LOG_INFO`（未标定/到位/停止），每条 ≤64 B；不修改 `Dart vis` 行与现有监控行格式。
- **DartStudio**：参数页按 `ParamInfo 0x25` 动态渲染，无需改代码；实时遥测/示波器已有 yaw 目标/位置/速度与视觉输入，可直接观察目标变化。
- **`tools/fake_vision.py`**：不改。现有 `--wave fixed/sweep/toggle`、`--yaw-deg`、`--t-offset`、`--send-mode`、`--inject-noise` 和按键 `s`（有/无目标）、`[`/`]`（步进 0.5° 模拟残差变化）、`p`（离线）、`e`（坏 CRC）已足够台架验证；无新增台架工具计划。

### 3.6 主机测试（`test/host_test.cpp` 新增 `TestFiveM()`，并在 `main()` 中 `TestFiveK()` 之后注册）

| 编号 | 用例 | 验证点 |
|---:|---|---|
| 1 | 参数表与门控 | `ParamId 45/46` 存在、默认值/范围正确、`SetParam` 在 Manual 空闲允许、Automatic/busy/Latched 拒绝、`ResetAll` 恢复默认、`Count()==38`（5l 未实施时）且 ≤48；`SchemaHash` 随新增参数变化 |
| 2 | 门控 | `allow=false`（故障/无力/急停/未回零/手动非 Aim 组/遥控离线且非接管/`leave_manual`）时保持 `Disabled`、即使 `has_target` 大误差也绝不 `set_target`；`allow=true` 才进入 `WaitSettle` |
| 3 | 停稳与延迟 | 不 `yaw_settled` 不计时；连续 100 ms 才计延迟；`t_offset=100` 时延迟 150 ms、`0` 时 100 ms、`25600` 时 400 ms；期间 `yaw_settled` 变假回 `WaitSettle` |
| 4 | 新帧识别与平均 | 同一 `rx_ok` 的重复 `Update` 不重复计数；3 个新帧后才决策；平均正确；`!online`/`!has_target`/`dir_sign_mismatch` 清窗；600 ms 超时清窗 |
| 5 | 到位与 `direction` | `|avg|<=tolerance && direction=0` → `aligned=true` 且不写目标；`direction=1/2` 不判 `aligned` 且不写目标；`direction=0` 但 `|avg|>tolerance` 仍按 `yaw` 精调（B 版口径，测试固定该行为） |
| 6 | 换算与符号 | 正/负 `gain` 使目标同号/反号变化；`gain=0` 不动作且不故障；大 `yaw=π` 单次增量被 3° 视觉限幅；`moves` 达 3 后 `give_up_` 不再写目标 |
| 7 | 软限位与死顶 | 目标在 `yaw_max` 附近正修正被夹到 `yaw_max`；已在 `yaw_max` 且同向不再写目标并 `give_up_`；反向修正可向内移动 |
| 8 | 保持/再捕获/滞环 | 到位后目标变化 >0.30° 连续窗触发新一轮 `WaitSettle→WaitDelay→Collect`；≤0.30° 保持不动作；`aligned` 在窗口更新时正确翻转 |
| 9 | 离线/无目标/符号矛盾 | 采集/保持中离线或无目标：目标保持、无写目标、不故障；恢复后重新收敛；符号矛盾帧不动作 |
| 10 | 超时/复位 | 3 s 未停稳进入 `Hold` 且不故障、不写目标；`allow=false` 复位后 `moves/give_up/aligned` 清零；参数版本变化（模拟）由适配层 Reset 的行为在集成检查中说明 |
| 11 | 与 `HostPort`/`VisionTracker` 联测 | 用 `EncodeVisionFrame` 生成真实帧喂 `VisionTracker`，取 `Snapshot` 驱动 `VisionAim`（`rx_ok` 变化），验证端到端一帧/三帧节拍和 `t_offset` 延迟；确认不改 `TelemetryVision` 26 B/`TelemetryFast` 103 B/`TelemetryEvent` 50 B 断言仍通过 |

测试规范：沿用现有 `Check`/`Near` 风格，只测需求行为与边界，不给内部函数补无效输入测试；不引入 `std::vector` 到 `src/`（测试可用）。

---

## 4. 阶段划分、改动清单与验收

### 4.1 阶段划分表

| 阶段 | 内容 | 改动文件 | 完成/退出条件 |
|---:|---|---|---|
| 1 纯逻辑与参数 | 新增 `vision_aim` 状态机；加 `ParamId 45/46` 与 `RuntimeParams`；写 `TestFiveM` | `src/vision_aim.hpp`、`src/vision_aim.cpp`、`src/dart_params.hpp`、`src/tunable_params.hpp`、`src/tunable_params.cpp`、`test/host_test.cpp` | 主机 `g++ -std=c++17 -Wall -Wextra -Werror -O1` 零错零警告；`host_test.exe` PASS（旧用例全过 + `TestFiveM`）；纯逻辑依赖检查零输出；`hx711_port_test.exe` 仍 PASS 2193 |
| 2 适配层接入与文档 | `LauncherHardware` 成员、`UpdateVisionAim`、10 ms 块调用、参数版本变化 Reset、稀疏日志；README 更新 | `src/hw/launcher_hw.hpp`、`src/hw/launcher_hw.cpp`、`README.md` | 主机测试复跑 PASS；纯逻辑检查零输出；`dart-fw` 下 `cmake --build --preset debug -j 1` 零错、模块零新警告；确认 `app_main.cpp.obj`、`launcher_hw.cpp.obj`、`tunable_params.cpp.obj`、`vision_aim.cpp.obj` 已重编；记录 RAM/FLASH 与 `DevC.elf` SHA-256 |
| 3 独立审查 | reviewer 按需求/安全红线/规范审 diff 并要求主机测试与构建证据；worker 修复后复审 | 不新增实现文件；可能按审查意见小改阶段 1/2 文件 | reviewer `APPROVED`（含独立复跑主机测试、依赖检查、固件构建或核对证据） |
| 4 台架标定与验证 | 按 4.3 用 `fake_vision.py` + DartStudio 在台架验证门控、延迟、保持、离线、方向、增益符号/比例、软限位；标定 `VisionAimGain` | 原则上无代码改动；发现问题回到阶段 1/2 修复后重跑阶段 3 | 4.3 台架步骤全部通过并记录：`gain` 实测值、方向、软限位行为、无故障/无误动作；形成台架记录 |
| 5 标定默认值固化（若用户确认） | 将台架实测 `VisionYawGain`（必要时 `VisionAimTolerance`）写回 `dart_params.hpp` 默认常量并同步 README，重新构建 | `src/dart_params.hpp`、`README.md` | 主机测试复跑 PASS；`cmake --build --preset debug -j 1` 通过且 `app_main.cpp.obj` 重编；新 ELF SHA-256 记录；可并入下一次审查或快速复审 |
| 6 实车/真实视觉验收 | 真实视觉 `always` 模式 + `bridge_agent --vision-pty`，对固定目标/±280 mm 目标实测闭环收敛、方向、25 m 精度、与 `Dart vis` 一致性、离线/无目标/坏帧/方向矛盾行为 | 无代码改动（除非现场发现缺陷回到阶段 1/2） | 4.4 实车项目通过并留存串口/DartStudio 记录；不由本方案声称已通过 |

### 4.2 改动文件清单与理由

| 文件 | 改动 | 理由 |
|---|---|---|
| `src/vision_aim.hpp`（新增） | `VisionAimState`、`VisionAimInput/Output`、`VisionAim` 类声明 | 纯逻辑视觉瞄准状态机，主机可测、无 HAL 依赖 |
| `src/vision_aim.cpp`（新增） | 5 状态机实现、新帧识别、延迟、3 帧平均、决策、限位/限步/超时、`Reset` | 把延迟/停稳/平均/防抖/防饱和全部集中在纯逻辑层，便于单测和审查 |
| `src/dart_params.hpp` | 新增 `kVisionYawGain=0.0`、`kVisionAimTolerance=Radians(0.15)`、`kVisionAimReacquireRad=Radians(0.30)`、`kVisionAimMaxStepRad=Radians(3.0)`、`kVisionAimFrames=3`、`kVisionAimSettleStableMs=100`、`kVisionAimLatencyMarginMs=50`、`kVisionAimMinDelayMs=100`、`kVisionAimMaxDelayMs=400`、`kVisionAimCollectTimeoutMs=600`、`kVisionAimSettleTimeoutMs=3000`、`kVisionAimMaxMoves=3` | 常量集中、`constexpr`、不新增宏；默认值/范围可追溯 |
| `src/tunable_params.hpp` | `ParamId::{VisionYawGain=45, VisionAimTolerance=46}`；`RuntimeParams` 增 `vision_yaw_gain`、`vision_aim_tolerance` | 在线调参白名单与运行时参数承载 |
| `src/tunable_params.cpp` | 参数表 2 行、`ReadField/WriteField` 分支 | 与现有参数机制一致；`SchemaHash` 自动更新 |
| `src/hw/launcher_hw.hpp` | 增 `VisionAim vision_aim_;`、`void UpdateVisionAim();` | 适配层持有纯逻辑对象；不改变 `LauncherIo` 接口 |
| `src/hw/launcher_hw.cpp` | 10 ms 块中调用 `UpdateVisionAim()`；实现门控/快照读取/`SetYaw`/参数版本 Reset/稀疏日志；`CommitParams` 变化时 Reset | 唯一接线点；复用现有 `SetYaw`、软限位、保持机制；不碰安全与流程 |
| `test/host_test.cpp` | 新增 `TestFiveM()` 并注册；沿用 `VisionTracker`/`EncodeVisionFrame` | 主机回归覆盖全部需求/安全边界 |
| `README.md` | 更新“视觉输入”从只读改为“只读 + 可选 yaw 瞄准”；补参数 45/46、门控、状态机口径、默认 0/标定、日志、台架/实车步骤 | 交付文档与现场操作依据 |

### 4.3 不改的文件清单

- `src/safety.{hpp,cpp}`、`src/launch_sequence.{hpp,cpp}`、`src/match_flow.{hpp,cpp}`、`src/mode_logic.{hpp,cpp}`、`src/motor_axis.{hpp,cpp}`、`src/yaw_geometry.{hpp,cpp}`、`src/launcher_io.hpp`、`src/dart_inventory.*`、`src/pid.*`、`src/slider_pair.*`、`src/servo_ramp.*`、`src/stall_guard.*`、`src/buzzer_pattern.*`、`src/tension_modbus.*`、`src/host_protocol.{hpp,cpp}`、`src/hw/host_port.{hpp,cpp}`、`src/hw/host_port` 的 `ParamList` 容量（当前 48 足够 38/46 项）；
- `tools/fake_vision.py`、`tools/dart_studio/**`、`tools/fake_referee.py`；
- BSP/CAN/时钟/YAML（`User/RobotConfig/artisans_dart.yaml`）、`xrobot.lock`、`xrobot-main` 生成文件、`Modules/QDU-Robomaster/Referee`；
- `plans/**`（本方案与 5l 等既有任务文档不因实现而改；handoff 由主对话验收后维护）；
- 不新增 `vision_port.*`（5k 已有 USB CDC 解析与 `VisionTracker`，不重复造口）。

### 4.4 验收标准（可勾选）

**A. 主机与静态检查**
- [ ] `C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher` 工作副本基线核对：分支 `snapshot/local-working-copy`、HEAD `c0efe56`、无预存未提交改动被覆盖；
- [ ] 主机测试命令（README 同款）`g++ -std=c++17 -Wall -Wextra -Werror -O1 -Isrc test\host_test.cpp (src\*.cpp) -o build-host\host_test.exe` 零错零警告；
- [ ] `host_test.exe` 输出 `PASS: ... checks`，且新增 `TestFiveM` 用例（3.6 表 1~11）全部执行并通过；`hx711_port_test.exe` 仍 `PASS: 2193`（未改 HX711）；
- [ ] 纯逻辑依赖检查（`Select-String -Path src\*.hpp, src\*.cpp -Pattern '#include\s*[<"](libxr|stm32|cmsis|FreeRTOS|main\.h)|#define'`）无输出；
- [ ] 代码规范核对：`src/` 无 `vector`/`function`/异常/RTTI 新增；无新增宏；常量 `constexpr`；枚举 `enum class`；`XR_LOG_*` 单条 ≤64 B；只改允许文件；无防御性分支。

**B. 固件构建**
- [ ] 在 `dart-fw` 执行 `cmake --build --preset debug -j 1` 零错，模块无新增警告（已知旧警告另计）；
- [ ] 因新增 `LauncherHardware` 成员会改变 `sizeof(DartLauncher)`，确认 `app_main.cpp.obj`、`launcher_hw.cpp.obj`、`tunable_params.cpp.obj`、`vision_aim.cpp.obj` 全部重编（查构建输出/时间戳）；
- [ ] 记录 `build/debug/DevC.elf` SHA-256、RAM/FLASH 使用量；与 5k 的 `98b86904…2141`、RAM 35448 B / FLASH 254420 B 对比，增量合理且无异常；
- [ ] 不运行 `xrobot setup`/`xrobot gen`，不改 YAML。

**C. 审查**
- [ ] reviewer 按本方案、5k 基线、handoff 安全规则与代码规范审查 diff 并独立复跑主机测试/依赖检查/构建；
- [ ] 确认：不改 `FireBlocker`/`SliderMustHold`/`LockOpenAllowed`/`Aimed`/流程/模式逻辑；视觉状态不产生任何 `SafetyFault`；无新增防御性代码；无遥测布局变化；无参数表冲突（37..44 与 45..46）；无相关旧行为开关；
- [ ] reviewer `APPROVED`。

**D. 台架步骤（阶段 4；用户/worker 在安全条件下执行，烧录由用户做）**
- [ ] 准备：确认按现有安全流程退膛/解除储能、前方无人、手离开机构；无镖（yaw 台架可不带镖）；yaw 已回零；视觉程序用 `fake_vision.py --port <串口或 PTY> --send-mode always --wave fixed --yaw-deg 0 --t-offset 100`；DartStudio 通过 `bridge_agent.py --vision-pty` 或直连串口观察；
- [ ] **未标定保护**：保持默认 `VisionYawGain=0`，在手动 Aim 组给固定 `+2.5°` 视觉目标：`Dart vis on=1 st=1 yaw=+0.0436`，yaw 目标/位置不应改变；日志出现“视觉瞄准: 未标定 增益=0”（或至少无动作）；无故障/无蜂鸣器；
- [ ] **门控**：无目标（按 `s`）→ 无动作，yaw 保持；停发/按 `p` 超过 200 ms → 离线，无动作、无故障；恢复后重新采样；手动非 Aim 组（左拨杆中/下）→ 视觉不驱动；摇杆横向推 yaw → 视觉不抢，松手回中后才恢复；切无力/复位/急停 → yaw 保持且视觉复位；
- [ ] **延迟/平均/保持**：`+2.5°` 固定目标在 `gain=0` 下不动作；`t_offset` 分别设 100/0/25600，行为不卡死（延迟上限 400 ms）；连续帧间隔下不因重复快照多加帧（可通过日志/动作时刻观察，精确由主机测试覆盖）；
- [ ] **增益方向与比例标定**：手动 Aim 组、未锁住、流程空闲下可写参数；按 3.3 方法记录 `P0/V0`、手动点动 yaw 2~4 输出圈、等停稳+≥延迟读 `P1/V1`，计算 `gain=-ΔP/ΔV`；通过 DartStudio 写 `ParamId 45`；先小增益（如 ±100）确认正 `yaw` 对应的 yaw 目标方向是物理向左/逆时针（从上方看）；再写入标定值（旧几何参考 ±949.5）；写参数后确认视觉模块因版本变化重新开始（无需切模式）；
- [ ] **闭环方向验证（假视觉开环配合按键）**：固定 `+2.0°` 目标、写入正确符号/量级 gain：yaw 目标应移动 `gain*2°` 对应量（如 949.5 → 约 33.1 输出 rad ≈ 5.27 圈输出轴；台架先用小角度/小增益防撞限位）；Yaw 位置到目标后，用 `[` 逐步把假视觉 yaw 降到 0 模拟残差消失，确认再等延迟+3 帧后判到位、目标不再变化；再用 `]` 加到 +2.5° 模拟目标移动，确认超过 0.30° 后重新修正；按 `s`/`p` 验证保持；反向 `yaw=-2°` 验证目标反向；
- [ ] **软限位/死顶**：在接近 yaw 软限位一侧给同向大误差，确认目标被夹在 `Minimum()/Maximum()`、不反复重设同一目标、进入停止且无故障；反向误差可回退；全程电机无持续顶限位异响/过热（必要时立即切无力）；
- [ ] **日志/遥测**：确认 `Dart vis` 行不变；`TelemetryVision` 26 B、`TelemetryFast` 103 B 不变；新日志均为短行；无新增 `SafetyFault`；
- [ ] **阶段 5（若确认）**：将实测 `kVisionYawGain`（及必要时的容差）回写 `dart_params.hpp` 默认值，复跑主机测试和 `cmake --build --preset debug -j 1`，确认 `app_main.cpp.obj` 重编并记录新 ELF SHA-256。若不确认，则记录“每次上电需 DartStudio 设参”的已知限制。

**E. 实车/真实视觉验收（阶段 6）**
- [ ] 真实视觉 `send_mode=always` + 小电脑 `bridge_agent.py --vision-pty` 接入，核对 `Dart vis` / `TelemetryVision` 的 `yaw/t_offset/rx_ok/rx_crc_errors/dir_sign_mismatch` 与视觉 `[TX]` 一致；`t_offset` 若为几万 ms 说明视觉端大端写反，先反馈视觉组（本方案延迟夹紧会兜住但不代表协议正确）；
- [ ] 固定目标台架/实车（先不带镖/近距离）：手动 Aim 组触发视觉瞄准，确认 yaw 收敛、`direction` 到 0 后 `aligned` 日志出现、目标不再抖；人为移动目标 ±280 mm（25 m 等效角约 ±0.64°），确认自动重新捕获并收敛；
- [ ] 自动模式：在安全前提下验证 `prepare_request`→上膛/锁止后 `fire` 流程中“瞄准：等 yaw / pitch 到位”能等到视觉修正后的目标并完成发射；确认 Aim 步不会因视觉离线/无目标卡死或报故障（离线时按当前目标保持，流程行为与 5k 相同）；确认 `Aim` 步 20 s 超时余量；
- [ ] 符号矛盾/坏帧/离线注入：不触发故障、yaw 不误动、恢复后自动正常；
- [ ] 25 m 固定小装甲（按考核条件另行安排）：记录每发落点/偏差，确认 0.15° 级容差和 `direction=0` 门限是否够用，必要时按实测噪声调整 `VisionAimTolerance`/再捕获阈值（代码常量，非在线参数）后返修；不宣称本方案未经实车即通过 25 m 精度。

### 4.5 建议的台架验证命令（供 worker/现场参考）

```powershell
# 主机测试（模块根目录）
$env:PATH = "C:\Users\Lenovo\AppData\Local\Programs\Webots\msys64\mingw64\bin;" + $env:PATH
Set-Location C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher
$src = (Get-ChildItem src\*.cpp).FullName
g++ -std=c++17 -Wall -Wextra -Werror -O1 -Isrc test\host_test.cpp $src -o build-host\host_test.exe
.\build-host\host_test.exe
Select-String -Path src\*.hpp, src\*.cpp -Pattern '#include\s*[<"](libxr|stm32|cmsis|FreeRTOS|main\.h)|#define'

# 固件构建（dart-fw）
Set-Location C:\Users\Lenovo\Desktop\xrobot\dart-fw
cmake --build --preset debug -j 1
Get-FileHash build\debug\DevC.elf -Algorithm SHA256

# 假视觉（台架）
python dart-fw\Modules\local\DartLauncher\tools\fake_vision.py --dry-run --wave fixed --yaw-deg 2.5 --count 2
python dart-fw\Modules\local\DartLauncher\tools\fake_vision.py --port <COMx或PTY> --send-mode always --wave fixed --yaw-deg 2.5 --t-offset 100
```

（烧录由用户按既有 OpenOCD 命令执行；烧录/断电前先退膛、确认机构解除储能、滑块不托持未锁住发射机构、手离开机构、前方无人。）

---

## 5. 风险点与需人工确认处（最多 5 条）

| # | 事项 | 类别 | 说明/建议 |
|---:|---|---|---|
| 1 | `direction==0`（±2°、稳定 1 s）与 25 m 约 0.15° 精度的矛盾 | **实现前必须决定** | 需求写“`direction==0` 时停止调整/保持”，但 ±2° 会停在仍偏 2° 的位置，25 m 必然脱靶。B 版默认：`direction==0 && |avg|<=0.15°` 才判到位/停止精调；`direction==0` 但 `|avg|>容差` 继续用 `yaw` 精调；`direction==0` 且误差在容差~0.30° 滞环内保持不判到位。请合稿确认口径（见第 6 节） |
| 2 | 视觉增益默认 0 与“调参仅 RAM、重启丢失” | **实现前必须决定** | 符号/比例未知，默认 0 是唯一不驱动错误方向的安全值；但重启后回 0，比赛时无法靠 DartStudio 临时设参。B 版分两段：先默认 0 做台架标定；标定后按阶段 5 把实测 `kVisionYawGain` 回写 `dart_params.hpp` 默认值并重建烧录（或在 5l Flash 持久化落地后改存 Flash）。请确认是否接受该两段流程 |
| 3 | 比赛中 `match_override` 且遥控离线（`RemoteOptional`）是否允许视觉瞄准 | **实现前必须决定** | 需求写“手动/自动且遥控在线”，但比赛接管时遥控器允许离线且比赛流程会自动发射。B 版默认对 `match_override` 放行（仍要求非无力、无故障、非急停、yaw 已回零、未在回零、软限位内）；若要求严格遥控在线，比赛离线时视觉将不工作，请确认 |
| 4 | 视觉 `yaw` 左正与 yaw 输出轴符号/比例、相机安装方式 | **现场标定** | 旧几何只给中心约 949.5 输出 rad/视觉 rad 的参考值；符号（输出轴正方向对应物理左还是右）和实际杠杆/相机随动关系必须台架按 3.3/4.3 实测；若相机固定在底座而非随 yaw 平台转动，则 v1.1“增量”闭环语义不成立，需视觉组确认后重定方案 |
| 5 | 真实视觉 `t_offset`/帧率/抖动与发射前复核边界 | **现场标定**（含范围边界） | `t_offset` 若被视觉端写成大端（25600 ms）会被夹到 400 ms 延迟，需视觉组修正；真实帧率 15~30 Hz、连续帧抖动、`dir_sign_mismatch` 实际出现率需现场统计，必要时调容差/帧数（代码常量）。另：本方案不把视觉收敛并入 `Aimed()`/`FireBlocker`，所以“转完再看一次、偏差在容差内才发”在 `Aim` 步只体现为 yaw 到位即发；若要求视觉未复核绝不允许发射，需另立改安全门控/流程的任务，不在本方案偷偷放宽或阻塞 |

---

## 6. 一句话问题（自相矛盾/缺失且无安全默认值时列此）

- **问题**：`direction==0`（BIAO 仅在 ±2° 内稳定 1 s 后发出）时，固件是“立即停止一切精调并保持”，还是“仅在 `direction==0` 且 `|平均 yaw|≤0.15°` 时判到位/停止，`direction==0` 但超容差仍继续用 `yaw` 精调”（B 版默认，否则 25 m 精度不成立）？

其余缺口均有安全默认（增益 0 不驱动、离线/无目标保持、符号矛盾不动作不故障、比赛接管放行可关），不需另问。

---

## 附：本方案与既定约束的对应关系（自查）

- 只读调研 + 仅写本方案文档：已遵守（未改代码、未编译/烧录/提交、未读 A 版）；
- `src/` 纯逻辑：`vision_aim` 只包含标准头与 `vision_frame.hpp`/`dart_params.hpp`，不引用 LibXR/HAL/RTOS；
- 不写防御性代码：只在入口检查 `allow`/`vision` 状态与外部参数（`gain`/`tolerance` 来自已校验的参数表）；不对不会发生的内部状态加分支；不新增宏；日志 ≤64 B；最小改动范围；
- 安全红线：不改 `Safety`/`FireBlocker`/`SliderMustHold`/`LockOpenAllowed`/`Aim`/流程；视觉仅调用 `SetYaw` 写目标，软限位仍由 `MotorAxis::SetTarget` 的 `Clamp(Minimum(),Maximum())` 强制；`StopMotors` 对 yaw 的保持逻辑不变。

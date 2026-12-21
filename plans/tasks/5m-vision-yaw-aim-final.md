# 任务 5m 定稿：视觉 yaw 增量闭环瞄准接入（仅 yaw，只读视觉之外的首个执行器消费者）

- **日期**：2026-12-19
- **任务号**：5m
- **状态**：已规划（待派 worker 实施）
- **来源**：A 版 `plans/tasks/5m-vision-yaw-aim-proposal-main.md`（主对话）+ B 版 `plans/tasks/5m-vision-yaw-aim-proposal-planner.md`（planner 独立方案）合稿
- **目标工作副本**：`C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher`（分支 `snapshot/local-working-copy`，基线 HEAD `c0efe56`，工作区干净；保留既有改动，**严禁运行 `xrobot setup` / `xrobot setup --update` / `xrobot gen`**）
- **上游依据**：2026-12-19 视觉组交接“嵌入式需要做什么”条目 4；`plans/rules-2027-dart.md` 第五节第 12 条；`plans/vision-protocol-v1.1.md`；`handoff.md`（2026-12-19 版）

---

## 一、背景与需求

1. 5k 已完成并上板：C 板 USB CDC 单口滑窗解复用视觉 16 B `0xA5` 帧（CRC16-Modbus）→ `VisionTracker` → `VisionSnapshot`（200 ms 离线、`online/has_target/dir_sign_mismatch/yaw_rad/direction/t_offset_ms/rx_ok/rx_invalid`），仅写 `TelemetryVision 0x12`、`safety_flags` bit8/bit9 与 `Dart vis` 日志，**不驱动电机**。`host_port_.GetVisionSnapshot(now_ms)` 已线程安全可用。
2. 本任务：在允许的控制状态下消费视觉 `yaw`，驱动 yaw 轴（M2006）闭环对准：
   - `online && has_target` 时把视觉增量 `yaw_rad` 换算成 yaw 输出轴目标增量，左正右负对齐现有坐标；
   - `direction==0`（BIAO 稳定对准 1 s 后给出）时停止调整并保持；视觉离线/无目标时保持当前目标；
   - 仍受现有 yaw 软限位（4j 实学 `Minimum()/Maximum()`）、`SliderMustHold` 等安全机制约束；
   - 视觉状态本身绝不触发 `SafetyFault`、不阻塞/不触发任何流程。
3. 已核实的关键事实：
   - `LauncherHardware::SetYaw(double)`（`launcher_hw.cpp:1279`）当前无任何流程/控制器调用；自动流程“瞄准”只等 `Aimed()`，yaw 停在回零中点或手动点动后的保持位置。本任务是第一处程序化 yaw 目标控制。
   - yaw 轴：M2006 36:1、导程 4 mm，`AxisConfig` 单位为输出轴 rad；`YawConfig()` `end_margin=2π`、`hold_on_release=true`；`MotorAxis::Minimum()=-span/2+end_margin`、`Maximum()=span/2-end_margin`（4j 双端回零实学 `span=43.375 rev`）；`SetTarget/RampTo` 均按软限位 `Clamp`；`Aimed()` 用 `Settled(kYawTolerance, kYawVelocityTolerance)`（约 0.05 rev / 0.1 rev/s 输出轴）。
   - 旧几何 `s=R sinψ`（`kYawRadius=0.6045 m`，旧 CAD）：中心处 1 视觉 rad ≈ `2π·kYawRadius/kYawLead ≈ 949.5` 输出轴 rad（≈151 输出圈）；4j 后 `YawGeometry` 不接控制链路，该值只作参考，**符号与比例必须台架标定**。
   - 在线调参表当前 `ParamId` 1..36；5l 定稿占 37..44（尚未实施）；`host_port.cpp` `ParamList` 用 `std::array<float,48>`，38/46 项均够；DartStudio 按 `0x31 ParamInfo` 动态显示新参数，无需改前端。
   - 视觉口径：`yaw` 是每帧独立的“当前应转多少”增量（±π，左正/逆时针），不累加；`state=1` 有目标、`0` 无目标；`t_offset` 为处理耗时 ms；`timestamp_ms` 为视觉时钟不可跨设备对齐；`direction` ±2° 过粗，25 m 小装甲命中约需 0.15°；BIAO 的 `direction==0` 需稳定对准 1 s 才发。
4. 边界：不改 16 B 上行帧/`TelemetryVision`/`TelemetryFast`/`TelemetryEvent`；不改 `Safety`/`FireBlocker`/`SliderMustHold`/`LockOpenAllowed`/`Aimed()`/`LaunchSequence`/`MatchFlow`/`ModeLogic`/`MotorAxis` 通用逻辑；不改 `YawGeometry`、YAML、`xrobot_main.hpp`、`xrobot.lock`；不改 DartStudio 与 `tools/fake_vision.py`；不实现下行帧/目标运动预测/发射门控接入。

---

## 二、方案对比与采纳

| # | 议题 | A 版（主对话） | B 版（planner） | 采纳 | 理由 |
|---:|---|---|---|---|---|
| 1 | 纯逻辑模块与状态机 | `src/vision_aim.{hpp,cpp}`，9 状态，显式 `Moving/AtLimit/Timeout/HoldNoTarget` | `src/vision_aim.{hpp,cpp}`，5 状态 `Disabled/WaitSettle/WaitDelay/Collect/Hold` + `moves_/give_up_/aligned_` | **B** | 状态更少、用 `WaitSettle` 覆盖移动等待，配合 `moves_` 上限、`give_up_` 与滞环已覆盖 A 的显式状态；实现与测试更简单 |
| 2 | 换算参数与默认值 | 4 个参数：sign、scale、tolerance、max_step；默认直接生效（sign=+1, scale≈949.5） | 2 个参数：有符号 `VisionYawGain` 默认 **0**、`VisionAimTolerance` 默认 0.15°；max_step=3° 为常量 | **B** | 符号/比例未知，默认 0 = 未标定不驱动，是唯一不会把目标推反的安全默认；有符号增益把符号与比例合一，减少参数；3° 单步限幅用常量即可 |
| 3 | `direction==0` 判定 | 字面执行：`direction==0` 或 `|mean|≤tol` 均判对准停止 | `direction==0 && |avg|≤tol` 才判 `aligned`；`direction==0` 但超容差继续用 `yaw` 精调；`tolerance<|avg|≤0.30°` 滞环保持 | **B（需人工确认 1）** | 25 m 命中需约 0.15°，字面一看到 ±2° 的 `direction==0` 就停会留残差；B 口径兼顾 BIAO 语义与精度；若用户坚持字面，只需改判据一行 |
| 4 | 停稳后延迟 | 固定 150 ms + 采 3 新帧（窗口 200 ms） | `Settled` 连续稳定 100 ms 后，再等 `Clamp(t_offset+50, 100, 400)` ms | **B** | 延迟参考实际 `t_offset`，夹紧上限可兜住视觉端误写大端（25600→400 ms）而不卡死 |
| 5 | 采样窗口与异常帧 | 3 帧全有效，否则回 `WaitSettle` | 3 个新到达合法目标帧（`rx_ok` 变化识别），无效帧/离线/无目标/符号矛盾清窗；600 ms 超时重来 | **B** | 新帧识别避免重复快照多计帧；清窗+超时简单可靠；合并明确：无效帧清窗并回 `WaitSettle` 重新稳定，采集超 600 ms 也回 `WaitSettle` |
| 6 | 目标计算 | `当前实际位置 + gain*限幅误差` | `当前目标 + gain*限幅(3°)误差` | **B** | `WaitSettle` 已保证到位，按目标累加不留位置跟随残差；仍每步 `Clamp` 到软限位，不跨轮积分 |
| 7 | 速度限制 | 用 `RampTo(target, kVisionYawSpeed=kYawCenterSpeed≈17.5 rad/s)` 限速 | 复用 `SetYaw()`→`SetTarget`（阶跃、无限速） | **A** | 视觉 2.5° 误差换算约 6.6 输出圈，阶跃目标会直接顶电流上限猛冲；`RampTo` 平滑且仍走 `MotorAxis` 软限位/`Settled`，复用现有机制 |
| 8 | 移动/停稳超时 | 6 s 超时→保持、无故障 | 3 s 未停稳 `give_up_` | **折中（A 数值）** | 半程 21.7 圈 @17.5 rad/s 最长约 7.8 s、典型 2.5° 约 2.9 s，3 s 会误判；统一取 `kVisionAimSettleTimeoutMs=8000`，超时仅 `Hold/give_up_`，绝不报故障 |
| 9 | 视觉丢失/无目标/符号矛盾 | 若在移动则发一次 `HoldPosition` 冻结当前位置 | 保持当前目标不动（已下发的目标继续走完）；清窗不动作 | **B** | 目标已由有效帧算出，让其走完再保持更平稳，也省去 `HoldPosition` 清积分；视觉状态不产生故障/阻断；恢复后重新采样 |
| 10 | 门控：流程忙 | 手动/自动都要求 `!sequence_.Busy()` | 自动模式允许流程忙时继续更新目标 | **A** | 流程忙时改 yaw 目标可能与发射“瞄准”步骤及 `FireBlocker` 的 `Aimed` 打架；本轮只做流程空闲时的闭环预瞄，流程内视觉瞄准接入（3c/自动发射）另立任务。手动 Aim 组要求 `yaw_rate==0` 且 `!sequence_.Busy()` |
| 11 | 比赛接管且遥控离线 | 要求 `remote_online` | `match_override && !estop` 放行（`RemoteOptional`） | **B（需人工确认 3）** | 3c 比赛中/结算中允许遥控离线且会自动发射，严格遥控在线会让视觉失效；保留 `!estop`、无故障、未回零等限制 |
| 12 | 参数版本变化 | 未明确 | `applied_params_version_` 变化时 `vision_aim_.Reset()` | **B** | 标定把增益 0 改为非 0 后能立即重新开始，不必切模式 |
| 13 | 台架工具 | 新增 `tools/vision_aim_bench.py` 发突发帧 | 复用 `fake_vision.py` 现有按键（`[`/`]` 步进 0.5°、`s`、`p`、`e`、`--t-offset`），不新增工具 | **B** | 现有工具已能模拟目标残差变化/离线/坏帧，最小范围修改 |
| 14 | 测试与日志 | 8 类用例；状态切换日志较多 | `TestFiveM()` 11 组；3 条稀疏 ≤64 B 状态日志 | **B** | 用例覆盖更全（含参数表/门控/延迟/新帧/再捕获/位置边界/端到端），日志稀疏不刷屏 |

未采纳摘要：A 的 9 状态机、4 参数与默认生效、字面 `direction==0` 停止、固定 150 ms、`HoldPosition` 冻结、自动模式流程忙时更新目标、新增台架脚本均未采纳（原因见上表）；A 的 `RampTo` 限速与“自动也要求流程空闲”被采纳。

---

## 三、定稿设计

### 3.1 新增纯逻辑模块 `src/vision_aim.{hpp,cpp}`

不依赖 LibXR/HAL/FreeRTOS，C++17 主机可测，固定容量，无 `new/malloc/vector/function/异常/RTTI`。

```cpp
namespace dart {
enum class VisionAimState : std::uint8_t { Disabled, WaitSettle, WaitDelay, Collect, Hold };

struct VisionAimInput {
    VisionSnapshot vision{};    // host_port_.GetVisionSnapshot(now_ms)
    std::uint32_t now_ms = 0;   // C 板单调毫秒（无符号差值处理回绕）
    bool allow = false;         // 外部门控汇总
    bool yaw_settled = false;   // MotorAxis::Settled(kYawTolerance, kYawVelocityTolerance)
    double yaw_target = 0;      // MotorAxis::Target()（输出轴 rad）
    double yaw_min = 0;         // MotorAxis::Minimum()
    double yaw_max = 0;         // MotorAxis::Maximum()
    double gain = 0;            // RuntimeParams.vision_yaw_gain（有符号，输出轴 rad / 视觉 rad）
    double tolerance = 0;       // RuntimeParams.vision_aim_tolerance（视觉 rad）
};

struct VisionAimOutput {
    bool set_target = false;    // 为真时调用方执行一次 RampTo(target_rad, kVisionYawSpeed)
    double target_rad = 0;
    VisionAimState state = VisionAimState::Disabled;
    bool aligned = false;       // 仅信息/日志，不参与安全与发射门控
};

class VisionAim {
public:
    VisionAimOutput Update(const VisionAimInput &in);
    void Reset();
    VisionAimState State() const;
    bool Aligned() const;
    // 私有：state_、帧窗累计、计时、moves_、give_up_、aligned_ 等固定成员
};
}
```

**状态机**：

| 状态 | 行为 | 离开 |
|---|---|---|
| `Disabled` | `allow==false`：清帧窗/计时/`moves_`/`aligned_`/`give_up_`，**不改 yaw 目标** | `allow==true` → `WaitSettle` |
| `WaitSettle` | 等 `yaw_settled` 连续 ≥ `kVisionAimSettleStableMs=100 ms`；记录 `delay_ms = Clamp(t_offset+50, 100, 400)`；未停稳累计超 `kVisionAimSettleTimeoutMs=8000 ms` → `Hold` 且 `give_up_=true`（不故障） | 稳定满足 → `WaitDelay`；`!yaw_settled` 清计时 |
| `WaitDelay` | 等 `now - delay_start ≥ delay_ms`；期间 `yaw_settled==false` 回 `WaitSettle` | 延时至 → `Collect`（清窗） |
| `Collect` | 只统计 `rx_ok` 变化的新帧：`!online \|\| !has_target \|\| dir_sign_mismatch` 清窗并回 `WaitSettle`；收满 `kVisionAimFrames=3` 帧求平均 `avg`；超过 `kVisionAimCollectTimeoutMs=600 ms` 回 `WaitSettle` | 3 帧完成 → 决策：动作后回 `WaitSettle`，否则进 `Hold` |
| `Hold` | 保持当前目标不动；继续以 3 帧窗口监视。窗完成时更新 `aligned_ = (|avg|≤tolerance && direction==Center)`；`|avg|≤tolerance` 清 `moves_` 保持 | `aligned_` 变化；或 `gain!=0 && !give_up_ && |avg|>kVisionAimReacquireRad(0.30°)` → 清 `moves_/aligned_` 回 `WaitSettle` 重新瞄准 |

**`Collect` 完成后的决策**：

1. `|avg| ≤ tolerance`：
   - `direction==Center(0)` → `aligned_=true`、`moves_=0`、`give_up_=false`、进 `Hold`，**不写目标**；
   - `direction!=Center`（方向尚未稳定）→ `aligned_=false`、进 `Hold`，不写目标，等方向变 0。
2. `|avg| > tolerance`：
   - `gain == 0`（未标定）→ `aligned_=false`、`Hold`、不写目标；`Hold` 内 `gain==0` 不再捕获（等参数版本变化/门控复位重新开始）；
   - `moves_ ≥ kVisionAimMaxMoves=3` → `aligned_=false`、`Hold`、`give_up_=true`；
   - 否则：`step = Clamp(avg, ±kVisionAimMaxStepRad=3°)`；`desired = Clamp(yaw_target + gain*step, yaw_min, yaw_max)`；若 `|desired - yaw_target| < 1e-6 rad`（已顶软限位同向）→ `aligned_=false`、`give_up_=true`、`Hold`、**不写目标**；否则输出 `set_target=true, target_rad=desired`，`moves_++`、`aligned_=false`，转 `WaitSettle`。

**防抖/防旧帧/防饱和/防死顶**：旧帧只认停稳 100 ms + 延迟后的 `rx_ok` 新帧；整轮只下一次目标，停稳复核后才再采样；`Hold` 内 0.30° 再捕获滞环；无积分器，目标由“当前目标 + 有符号增益 × 限幅平均残差”得到；单步视觉误差封顶 3°；外圈按实学软限位 `Clamp`，同向顶限即 `give_up_` 不重复下发；不做任何能使流程 `Fail()`/`SafetyFault` 的输出。

**常量（放 `src/dart_params.hpp`，`constexpr`）**：`kVisionYawGain=0.0`、`kVisionAimTolerance=Radians(0.15)`、`kVisionAimReacquireRad=Radians(0.30)`、`kVisionAimMaxStepRad=Radians(3.0)`、`kVisionAimFrames=3`、`kVisionAimSettleStableMs=100`、`kVisionAimLatencyMarginMs=50`、`kVisionAimMinDelayMs=100`、`kVisionAimMaxDelayMs=400`、`kVisionAimCollectTimeoutMs=600`、`kVisionAimSettleTimeoutMs=8000`、`kVisionAimMaxMoves=3`、`kVisionYawSpeed=kYawCenterSpeed`（`RampTo` 速率，输出轴 rad/s）。

### 3.2 在线可调参数（`src/tunable_params.{hpp,cpp}`，`ParamId` 45..46，避开 5l 的 37..44）

| ParamId | 枚举名 / 名称 | 默认 | 范围 | clamp_on_oob | 说明 |
|---:|---|---|---|---|---|
| 45 | `VisionYawGain` / `kVisionYawGain` | `0.0f` | `-3000.0f .. 3000.0f` | true | 有符号换算系数（输出轴 rad / 视觉 rad）；符号编码“视觉左正”对应输出轴增减；0 = 未标定不驱动 |
| 46 | `VisionAimTolerance` / `kVisionAimTolerance` | `Radians(0.15)` | `0.0005f .. 0.0175f`（≈0.03°..1°） | true | 到位/停止精调容差（视觉 rad） |

- `RuntimeParams` 增 `vision_yaw_gain`、`vision_aim_tolerance`；`kParamTable` 加 2 行；`ReadField/WriteField/ResetAll` 补齐；`SchemaHash` 自动更新，DartStudio 重新握手即可显示，无需改前端。
- 参数生效沿用 `CanWriteParams`（Powerless/Manual、非 Latched、无故障、非 busy/homing/cocking/decocking/slider_must_hold）；`CommitParams` 切换成功后若 `applied_params_version_` 变化，调用 `vision_aim_.Reset()` 使新增益立即生效。
- **标定流程（两段）**：默认增益 0 → 台架按标定法算 `gain = -ΔP/ΔV`（见验收 D）→ DartStudio 在线写 `ParamId 45` 验证闭环 → 确认后把实测值回写 `dart_params.hpp` 的 `kVisionYawGain` 默认常量并重建烧录（阶段 5）；调参仅 RAM，重启回默认，比赛前必须完成回写（或待 5l Flash 持久化落地）。

### 3.3 适配层接入（`src/hw/launcher_hw.{hpp,cpp}`）

- `LauncherHardware` 增成员 `VisionAim vision_aim_;` 与私有方法 `void UpdateVisionAim();`；不改 `LauncherIo` 接口。
- **调用点**：`Tick` 的 10 ms 块内，`if (state_.fault == SafetyFault::None) { ... }` 之后、`sequence_.Tick(...)` 之前（`launcher_hw.cpp:554` 与 `:555` 之间）。此时 `command_`（含 `match_.Update` 改写）、`ProcessHostActuators`、`Manual()` 已执行；`Manual()` 的 `Jog(0)` 先保持位置，随后视觉 `RampTo` 设定目标，下一次 `Jog(0)` 不会覆写。
- **门控**：
  ```cpp
  const bool manual = command_.mode == Mode::Manual;
  const bool automatic = command_.mode == Mode::Automatic;
  const bool allow = kYawInstalled && yaw_.Axis().Homed() && !Homing(yaw_.Axis()) &&
      (manual || automatic) && state_.fault == SafetyFault::None && !command_.estop &&
      (state_.remote_online || command_.match_override) && !command_.leave_manual &&
      ((manual && command_.group == ManualGroup::Aim && command_.yaw_rate == 0.0) || automatic) &&
      !sequence_.Busy();
  ```
  未回零/回零中、无力、故障、急停、手动非 Aim 组、手动摇杆有输入、流程忙 → `allow=false` → `vision_aim_.Reset()`，不改 yaw 目标；手动由既有 `Jog` 接管，视觉挂起，松手回中后再从 `WaitSettle` 重新开始。
- 输出动作：`out.set_target` → `yaw_.Axis().RampTo(out.target_rad, kVisionYawSpeed)`（仍受 `MotorAxis` 软限位 `Clamp`；`RampTo` 限速；`Settled`/`Aimed()` 语义不变）。
- 日志：只在边沿打 `XR_LOG_INFO`，每条 ≤64 B（中文按 3 B 计，`%s` 不得为空串）：
  - 未标定拦截（`gain==0` 且有目标误差时首次进入 Hold）：`视觉瞄准: 未标定 增益=0`
  - 到位：`视觉瞄准: 到位 yaw=%.2fdeg`（附视觉角）
  - 放弃/停止（顶限位/超次数/超时）：`视觉瞄准: 停止 yaw=%.2fdeg`
  不修改 `Dart vis`、`Dart yaw` 现有行格式；不新增遥测消息/字段。

### 3.4 遥测/上位机/工具

- `TelemetryVision 0x12`（26 B）、`TelemetryFast`（103 B）、`TelemetryEvent`（50 B）不变；`safety_flags` bit8/bit9 语义不变。
- DartStudio 无需改动：在线调参动态显示 45/46；遥测/示波器已有 yaw 目标/位置/速度与视觉输入。
- `tools/fake_vision.py` 不改：`--wave fixed/sweep`、`--yaw-deg`、`--t-offset`、`--send-mode`、`--inject-noise` 与 `[`/`]` 步进 0.5°、`s` 有/无目标、`p` 离线、`e` 坏 CRC 已够台架使用。

### 3.5 主机测试（`test/host_test.cpp` 新增 `TestFiveM()`，在 `main()` 中 `TestFiveK()` 之后注册）

1. 参数表与门控：`ParamId 45/46` 存在、默认/范围正确、`SetParam` 在 Manual 空闲允许、Automatic/busy/Latched 拒绝、`ResetAll` 恢复默认、`Count()==38` 且 ≤48、`SchemaHash` 变化。
2. 门控：`allow=false`（故障/无力/急停/未回零/手动非 Aim/摇杆输入/流程忙/遥控离线且非接管/`leave_manual`）→ `Disabled`，即使大误差目标也绝不 `set_target`。
3. 停稳与延迟：不 `yaw_settled` 不计时；连续 100 ms 才计时；`t_offset=100→150 ms`、`0→100 ms`、`25600→400 ms`；期间失稳回 `WaitSettle`。
4. 新帧识别与平均：相同 `rx_ok` 重复 `Update` 不重复计数；3 个新帧后决策且均值正确；`!online`/`!has_target`/`dir_sign_mismatch` 清窗回 `WaitSettle`；600 ms 超时清窗。
5. 到位与 `direction`：`|avg|≤tol && direction=0` → `aligned=true` 不写目标；`direction=1/2` 不判 aligned；`direction=0` 且 `|avg|>tol` 仍按 yaw 精调。
6. 换算与符号：正/负 `gain` 使目标同号/反号变化；`gain=0` 不动作；大 `yaw=π` 单次增量被 3° 限幅；`moves_==3` 后 `give_up_` 不再写目标。
7. 软限位与死顶：目标夹到 `yaw_max/yaw_min`；已在极限同向不再写目标并 `give_up_`；反向修正可向内移动。
8. 保持/再捕获/滞环：到位后误差 >0.30° 触发新一轮；≤0.30° 保持；`aligned` 翻转正确。
9. 离线/无目标/符号矛盾：目标保持不变、不写目标、不故障；恢复后重新收敛；矛盾帧不动作。
10. 超时/复位：8 s 未停稳进 `Hold` 且不故障；`allow=false` 清零 `moves_/give_up_/aligned_`。
11. 与 `VisionTracker` 联测：用 `EncodeVisionFrame` 喂 `VisionTracker` 取 `Snapshot` 驱动 `VisionAim`，验证端到端帧节拍/`t_offset` 延迟；既有 `TelemetryVision 26 B`/`TelemetryFast 103 B`/`TelemetryEvent 50 B` 断言仍过。

沿用现有 `Check`/`Near` 风格，只测需求行为与边界；测试可用 `std::vector`，`src/` 不可。

---

## 四、阶段划分与改动文件清单

| 阶段 | 内容 | 文件 | 退出条件 |
|---:|---|---|---|
| 1 纯逻辑与参数 | `VisionAim` 状态机；`ParamId 45/46` 与 `RuntimeParams`；`TestFiveM` | 新增 `src/vision_aim.hpp/.cpp`；`src/dart_params.hpp`；`src/tunable_params.hpp/.cpp`；`test/host_test.cpp` | 主机 `g++ -std=c++17 -Wall -Wextra -Werror -O1` 零错零警告；`host_test.exe` PASS（旧用例 + `TestFiveM`）；纯逻辑依赖检查零输出；`hx711_port_test.exe` PASS 2193 |
| 2 适配与文档 | `LauncherHardware` 成员/`UpdateVisionAim()`/10 ms 块调用/参数版本 Reset/稀疏日志；README | `src/hw/launcher_hw.hpp/.cpp`；`README.md` | 主机测试复跑 PASS；`cmake --build --preset debug -j 1` 零错、模块零新警告；`app_main.cpp.obj`、`launcher_hw.cpp.obj`、`tunable_params.cpp.obj`、`vision_aim.cpp.obj` 已重编；记录 RAM/FLASH 与 `DevC.elf` SHA-256 |
| 3 独立审查 | reviewer 按本定稿/安全红线/规范审 diff 并独立复跑；worker 修复后复审 | 不新增实现文件 | reviewer `APPROVED` |
| 4 台架标定与验证 | 按验收 D 用 `fake_vision.py` + DartStudio 在台架验证并标定 `VisionYawGain` | 原则上无改动 | 台架步骤全部通过并记录 `gain`、方向、软限位、无故障 |
| 5 标定默认值固化（确认后） | 实测 `VisionYawGain`（必要时容差）回写 `dart_params.hpp` 默认并重建 | `src/dart_params.hpp`；`README.md` | 主机测试复跑 PASS；固件构建通过且 `app_main.cpp.obj` 重编；新 ELF SHA-256 记录 |
| 6 实车/真实视觉验收 | 真实 BIAO + `bridge_agent --vision-pty` 对固定目标验证收敛、方向、精度、离线/坏帧 | 无代码改动（除现场缺陷返修） | 验收 E 通过并留串口/DartStudio 记录 |

**改动文件清单**：`src/vision_aim.hpp`（新）、`src/vision_aim.cpp`（新）、`src/dart_params.hpp`、`src/tunable_params.hpp`、`src/tunable_params.cpp`、`src/hw/launcher_hw.hpp`、`src/hw/launcher_hw.cpp`、`test/host_test.cpp`、`README.md`。

**不改清单**：`src/safety.*`、`src/launch_sequence.*`、`src/match_flow.*`、`src/mode_logic.*`、`src/motor_axis.*`、`src/yaw_geometry.*`、`src/launcher_io.hpp`、`src/vision_frame.*`、`src/host_protocol.*`、`src/hw/host_port.*`（含 `ParamList` 容量 48）、`src/dart_inventory.*`、`src/pid.*`、`src/slider_pair.*`、`src/servo_ramp.*`、`src/stall_guard.*`、`src/buzzer_pattern.*`、`src/tension_modbus.*`、`tools/fake_vision.py`、`tools/dart_studio/**`、`tools/fake_referee.py`、`User/RobotConfig/artisans_dart.yaml`、`User/xrobot_main.hpp`、`xrobot.lock`、`Modules/QDU-Robomaster/Referee`、`plans/**`（本定稿与 5l 等既有文档不改；handoff 由主对话验收后维护）。

---

## 五、验收标准

**A. 主机与静态检查**
- 基线核对：分支 `snapshot/local-working-copy`、HEAD `c0efe56`、工作区干净，不覆盖既有改动；
- `$env:PATH = "C:\Users\Lenovo\AppData\Local\Programs\Webots\msys64\mingw64\bin;" + $env:PATH`；在模块根目录 `$src = (Get-ChildItem src\*.cpp).FullName; g++ -std=c++17 -Wall -Wextra -Werror -O1 -Isrc test\host_test.cpp $src -o build-host\host_test.exe; .\build-host\host_test.exe` 零错零警告，PASS 且 `TestFiveM` 全部执行；`hx711_port_test.exe` 仍 PASS 2193；
- 纯逻辑依赖检查 `Select-String -Path src\*.hpp, src\*.cpp -Pattern '#include\s*[<"](libxr|stm32|cmsis|FreeRTOS|main\.h)|#define'` 零输出；
- 代码规范：`src/` 无新增 `vector`/`function`/异常/RTTI、无新增宏、`constexpr`/`enum class`、`XR_LOG_*` ≤64 B、无防御性分支、只改允许文件。

**B. 固件构建**
- `dart-fw` 下 `cmake --build --preset debug -j 1` 零错、模块零新警告（已知旧警告另计）；
- 因新增 `LauncherHardware` 成员会改 `sizeof(DartLauncher)`，确认 `app_main.cpp.obj`、`launcher_hw.cpp.obj`、`tunable_params.cpp.obj`、`vision_aim.cpp.obj` 已重编；
- 记录 `build/debug/DevC.elf` SHA-256、RAM/FLASH（对比 5k：RAM 35448 B / FLASH 254420 B，增量合理）；
- 不跑 `xrobot setup`/`xrobot gen`，不改 YAML。

**C. 审查**
- reviewer 按本定稿、5k 基线、handoff 安全规则与代码规范审查 diff 并独立复跑主机测试/依赖检查/构建；
- 确认：不改 `FireBlocker`/`SliderMustHold`/`LockOpenAllowed`/`Aimed`/流程/模式逻辑；视觉不产生任何 `SafetyFault`；无遥测布局变化；无参数号冲突（37..44 与 45..46）；无防御性代码；reviewer `APPROVED`。

**D. 台架步骤（烧录由用户做；烧录/断电前退膛、确认机构解除储能、滑块不托持未锁住机构、手离开机构、前方无人）**
1. 准备：手动 Aim 组、yaw 已回零；`fake_vision.py --port <COMx 或 PTY> --send-mode always --wave fixed --yaw-deg 0 --t-offset 100`；经 DartStudio 观察 `yaw_target/yaw_pos` 与 `Dart vis`。
2. **未标定保护**：保持默认 `VisionYawGain=0`，发 `+2.5°` 目标（`Dart vis on=1 st=1 yaw=+0.0436`）：yaw 目标/位置不动，出现 `视觉瞄准: 未标定 增益=0`，无故障/无蜂鸣器。
3. **门控**：按 `s` 无目标 → 保持无动作；按 `p` 停发 >200 ms → 离线、保持、无故障，恢复后重新采样；手动非 Aim 组（左拨杆中/下）→ 视觉不驱动；摇杆横向打杆 → 视觉不抢，回中后才恢复；切无力/故障/急停 → 视觉复位、yaw 保持。
4. **增益标定**：手动 Aim 组、未锁住、流程空闲下写参数；记录视觉 `yaw` 与 yaw 位置 `P0/V0`；手动点动 yaw 2~4 输出圈后停稳等过延迟，读 `P1/V1`，`gain = -ΔP/ΔV`；先写入小增益（如 ±100）确认正 `yaw` 对应的 yaw 目标/物理转向（从上方看逆时针/向左），再写入标定值（旧几何参考 ±949.5）。
5. **闭环方向验证**：固定 `+2.0°` 目标、写入正确符号/量级增益：yaw 目标移动 `gain*2°` 对应量（949.5 → 约 33.1 输出 rad ≈ 5.27 圈；台架先用小角度/小增益防撞限位）；到位后用 `[` 把假视觉 yaw 逐步降到 0 模拟残差消失，确认再等延迟+3 帧后判到位、目标不再变化；用 `]` 加到 +2.5° 确认 >0.30° 后重新修正；按 `s`/`p` 验证保持；`yaw=-2°` 验证反向；写新参数后无需切模式即可重新开始。
6. **软限位/死顶**：接近软限位一侧给同向大误差，确认目标夹在 `Minimum()/Maximum()`、不反复重设同一目标、进入停止且无故障；反向误差可回退；电机无持续顶限位异响/过热（异常立即切无力）。
7. **日志/遥测**：`Dart vis` 行不变；`TelemetryVision` 26 B、`TelemetryFast` 103 B 不变；新日志 ≤64 B；无新增 `SafetyFault`。
8. **阶段 5（确认后）**：回写实测 `kVisionYawGain` 到 `dart_params.hpp` 默认值，复跑主机测试与固件构建，确认 `app_main.cpp.obj` 重编并记录新 ELF SHA-256。

**E. 实车/真实视觉验收（后续）**
- 真实 BIAO `always` 模式 + `bridge_agent.py --vision-pty`：核对 `Dart vis`/`TelemetryVision` 的 `yaw/t_offset/rx_ok/rx_crc_errors/dir_sign_mismatch` 与视觉 `[TX]` 一致（`t_offset` 显示几万 ms 说明视觉端大端写反，反馈视觉组）；
- 固定目标先不带镖/近距离：手动 Aim 组触发视觉瞄准，确认收敛、`aligned` 日志出现、目标不抖；人为移动目标 ±280 mm（25 m 等效约 ±0.64°）确认自动重新捕获并收敛；
- 自动模式：确认流程空闲时预瞄、`Aim` 步等待视觉修正后的目标并完成发射；视觉离线/无目标时不卡死、不报故障（按当前目标保持）；核对 `Aim` 步 20 s 超时余量；
- 坏帧/符号矛盾/离线注入：不故障、不误动、恢复后正常；
- 25 m 固定小装甲：记录落点，核对 0.15° 容差与 `direction==0` 门限是否够用，必要时按噪声调容差/再捕获阈值（代码常量）。

---

## 六、风险点与需人工确认处

| # | 事项 | 类别 | 说明/定稿取舍 |
|---:|---|---|---|
| 1 | `direction==0`（±2°、稳定 1 s）与 25 m 约 0.15° 精度矛盾 | **需人工确认** | 定稿采纳 B：`direction==0 && |avg|≤0.15°` 才判到位；`direction==0` 但超容差仍用 `yaw` 精调；容差~0.30° 滞环保持不判到位。若用户坚持按交接字面“一看到 `direction==0` 就停止”，改判据一行即可，但 25 m 会留下最多约 2° 残差 |
| 2 | 视觉增益默认 0 + 调参仅 RAM | **需人工确认** | 默认 0 = 未标定不驱动（符号/比例未知时唯一安全默认）；台架标定后须执行阶段 5 把实测值回写 `dart_params.hpp` 并重建烧录；若不回写则每次上电需 DartStudio 在线设参。是否接受两段流程待确认 |
| 3 | 比赛接管 `match_override=true` 且遥控离线是否允许视觉瞄准 | **需人工确认** | 定稿采纳 B：`match_override && !estop` 放行（3c 比赛中/结算中允许遥控离线且会自动发射；否则视觉失效）；仍要求非无力、无故障、yaw 已回零且未在回零、流程空闲、软限位内。若要求严格遥控在线，改门控一行 |
| 4 | 视觉 yaw 左正与 yaw 输出轴符号/比例、相机安装方式 | **现场标定** | 旧几何只给中心约 949.5 输出 rad/视觉 rad 参考；符号与杠杆比例必须按验收 D 台架实测；本方案假设相机随 yaw 平台转动（或视觉每帧按当前图像重新给增量），若相机固定在底座/追运动目标，v1.1 增量闭环语义需与视觉组重定 |
| 5 | 视觉 `t_offset`/帧率/抖动与发射前复核边界 | **现场标定/范围边界** | `t_offset` 误写大端会被夹到 400 ms，需视觉组修正；真实帧率 15~30 Hz 抖动、符号矛盾出现率需现场统计后再调容差/帧数（常量）。本方案不把“视觉收敛”并入 `Aimed()`/`FireBlocker`：流程忙时视觉挂起，`Aim` 步只按已下发目标到位即发；“转完再看一次、偏差在容差内才发”的严格门控需另立任务修改流程/安全门控（不在本轮偷偷改动） |
| 6 | 手动 Aim 组视觉自动动 yaw | **操作须知** | 增益非 0 时，手动瞄准组看到目标会让 yaw 自动微调；摇杆输入优先并挂起视觉，松手回中后恢复。手动滑块/装弹组不驱动 yaw；操作手需知悉 |

---

## 七、后续（不在本轮）

- 流程/比赛内视觉瞄准接入：选中随机固定目标（`tgt=2`）时把“视觉复核在容差内”并入 `Aim` 步/发射门控，以及 3c 自动发射的瞄准流程；
- 视觉下行反馈帧（v2.0 草案，`0x5A` 由 bridge 回写 PTY）与目标 ID/预测补偿；
- 视觉离线自动回中/预置位（需用户定义行为）；
- 标定值 Flash 持久化（依赖 5l 的持久化方案或另立任务）；
- 5l 皮筋衰减监测（已规划、待用户指示派 worker）。

---

## 八、执行与台架标定记录（2026-12-20）

- **实现**：`51cc93e`（9 文件 `+1034/−4`，新增 `vision_aim.*`、`ParamId 45/46`、`UpdateVisionAim`、`TestFiveM`、README）；`host_test` PASS `1535009 checks`、`hx711` `2193`、纯逻辑依赖检查零输出、`cmake --build --preset debug -j 1` 通过（RAM `35568 B`/FLASH `258284 B`），reviewer 轮次 1 `APPROVED`（`5m-vision-yaw-aim-review-r1.md`）。
- **相机前提确认**：现场转发射架画面随转（相机装在随 yaw 旋转的炮筒/发射架上），增量步进闭环成立。
- **BIAO 配置**：`alignment_threshold_rad=0.002`（0.115° 进入）、`alignment_hold_threshold_rad` 已改 `0.0026`（0.149° 保持）、`alignment_stable_duration=1.0 s`；实测噪声 std 0.0046°；`t_offset=0` 系 `serial.timestamp_offset=0.0` 配置（非大端）。
- **第 1 轮标定（`+100`）**：写 `kVisionYawGain=+100`，`V0=0.047184 rad(2.7035°) dir=1`、`P0=81.7190 rad(13.006 rev)` → 3 步后 `V1=0.033705 rad(1.9312°)`、`P1=94.4578 rad(15.034 rev)`，`ΔP=12.7388 rad`、`ΔV=0.013479 rad`、`gain=ΔP/(V0−V1)=+945.1 rad/rad`（模型 `949.5·cosψ≈945` 吻合，符号正）；日志 `视觉瞄准: 停止 yaw=1.92deg`。
- **对中与收敛（写入 `+945`）**：移靶使 `yaw_pos≈0` 时 `Dart vis yaw≈0.019°、dir=0`；左向点开峰值 `V=+1.899°(0.03315 rad)`、`P=-31.063 rad` → 收敛 `V≈+0.017°`、`yaw_pos≈0.38 rad`、`dir=0`、`视觉瞄准: 到位 yaw=0.02deg`；右向峰值 `V=-2.165°`、`P=+35.046 rad` → `V≈-0.0088°`、`yaw_pos≈0.3926 rad`、`dir=0`、`到位 yaw=-0.01deg`；两次 `fault=0`。
- **安全测试**：SIGSTOP BIAO 2.5 s → `Dart vis on=0 st=1 age=2378ms`、`0x12 flags=2`、`yaw_target/yaw_pos` 保持、`fault=0`，SIGCONT 恢复 `on=1 age=88ms flags=7`；经 PTY 注入 `state=1 yaw=+0.060 rad(3.44°) direction=2` → `flags=15(dir_sign_mismatch)`、目标保持、`fault=0`，恢复 BIAO 后 `flags=7`。`dir_sign_mismatch` 保留 `kVisionDirDeadbandRad=2°` 死区（`|yaw|≤2°` 错向帧按 yaw 值处理，协议既定）。
- **阶段 5（`68fee8c`）**：`kVisionYawGain` 默认 `0.0→945.0`、`TestFiveM` 断言同步、README 更新；`host_test` PASS `1535010 checks`、`hx711` `2193`、纯逻辑依赖检查零输出、固件构建通过（RAM `35568 B`/FLASH `258284 B`，`app_main/launcher_hw/tunable_params/vision_aim` obj 21:10 重编），最终 `build/debug/DevC.elf` SHA-256 `75f91797d469a36ffc98f5215a328c9feec03f3f3eb29b7fcb6a3c47a8a61ce2`（9683272 B，21:10:39）；reviewer 轮次 2 `APPROVED`（`5m-vision-yaw-aim-review-r2.md`）。
- **状态**：最终镜像已构建待烧录（板上为初版 `51cc93e`，RAM 中 +945 重启回 0）；未实车。剩余：±280 mm 再捕获（PTY 注入或物理移靶）、坏 CRC 直测（可选）、`orientation_yaw`/物理炮筒零偏核对、25 m 与实车验收。

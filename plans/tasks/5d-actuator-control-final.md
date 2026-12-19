# 任务 5d 定稿方案：DartStudio 上位机控制 6020 摆臂角度与舵机脉宽

- **日期**：2026-11-30
- **状态**：已规划
- **依据方案**：
  - A 版（`主对话`）：`plans/tasks/5d-proposal-main.md`
  - B 版（`planner`）：`plans/tasks/5d-proposal-planner.md`
- **当前代码基线**：`dart-fw/Modules/local/DartLauncher/src/dart_params.hpp` 当前已启用 `kArmInstalled = true`、`kCrankInstalled = true`、`kCrankServoCalibrated = false`（推杆原始脉宽模式 `500 ~ 2500 µs`）、`kLockServoCalibrated = true`（锁止 `1500 ~ 2000 µs`，原始窗 `1469 ~ 2166 µs`）。本任务**不修改任何装配开关与既有标定常量**，同时完整支持舵机未标定 `[R]` 与已标定两种模式。
- **目标**：在现有 DartStudio 上位机与 C 板 `HostPort` 二进制协议上，安全可控地增加：
  1. **GM6020 摆臂角度控制**（支持限速柔和到位、原地停止保持与遥控器随时抢占）；
  2. **舵机脉宽控制**（推杆舵机 TD-8130MG `pwm_tim8_ch3` 兼容原始 `[R]` 500~2500 µs 与标定模式，以及受严格防误发射门控保护的锁止舵机 PM60S `pwm_tim8_ch2`）；
  3. **实时遥测回显与“执行器控制”标签页**（含一键释放、标定脉宽抓拍便签、完整安全门控提示）。

---

## 1. 方案对比与采纳

| 决策点 | A 版（`主对话`） | B 版（`planner`） | 采纳结论与理由 |
| --- | --- | --- | --- |
| **越界值处理（夹紧 vs 拒绝）** | 超范围静默夹紧并返回 `Clamped` | 超范围直接拒绝并返回 `OutOfRange`，不静默夹紧 | **采纳 B 版（拒绝返回 `OutOfRange`）**。原因：主动控制物理执行器时，手误多打一个 0（如把 `5°` 打成 `500°`）绝不能静默夹紧到极限位猛扫机构；拒绝并报错最安全 |
| **安全仲裁与遥控抢占架构** | 直接写在 `LauncherHardware` 中 | 抽离纯逻辑 `src/actuator_control.{hpp,cpp}`（`HostActuatorArbitrator` + 租约模型），全量纳入 `host_test.cpp` | **采纳 B 版纯逻辑抽离**。原因：将模式/故障/超温/锁止防误发射/遥控抢占/心跳超时全部纯逻辑化，可在主机单测 100% 闭环验证，极大降低上板风险 |
| **协议指令集与单位** | `0x40`（8 B，摆臂用 deg）+ `0x41`（12 B），无独立释放帧 | `0x40 ActuatorCmd`（10 B，摆臂用 rad + 可选 `speed`）+ `0x41 ActuatorAck`（10 B）+ `0x42 ActuatorReleaseAll`（0 B） | **采纳 B 版协议结构（`0x40/0x41/0x42`）**。原因：固件内部角度统一用 `rad`（前端显示与输入用 `deg` 换算），支持可选限速 `speed`（便于台架低速试探），并具备一键全部释放与断连自动释放 |
| **推杆未标定 `[R]` 路径处理** | 明确针对当前 `kCrankServoCalibrated=false`（`500~2500 µs`）设计原始脉宽斜坡过渡，首次唤醒不调 `SetConfig` | 基于旧基线侧重已标定模式，提供 `ServoRamp::AngleFromPulseUs` + `ServoPort::SetTargetPulseUs` | **采纳 A+B 融合**：已标定模式走 B 版 `ServoPort::SetTargetPulseUs` + `ServoRamp` 限速；未标定模式走 A 版原始脉宽 `crank_raw_pulse_` 按 `kCrankPulseRate`（200 µs/s）平滑斜坡过渡，且首次唤醒**严禁调用 `SetConfig`**（防打断共用 TIM8 的锁止舵机），范围严格遵循 `kCrankRawPulseMin..kCrankRawPulseMax`（`500~2500 µs`） |
| **`TelemetryFast` 向后兼容扩展** | 尾追加 7 B（`crank_pulse_us`, `lock_pulse_us`, `arm_raw`, `actuator_flags`），91→98 B | 尾追加 10 B（`lock_pulse_us`, `crank_pulse_us`, `arm_target_rad`, `lease_mask`, `stall_flag`），91→101 B | **采纳 A+B 融合（91 → 103 B ≤ 112 B）**：尾追加 12 B（`lock_pulse_us`, `crank_pulse_us`, `arm_target_rad`, `arm_raw`, `actuator_lease_mask`, `actuator_flags`），同时保留 6020 目标角、原始编码器 `raw`、双舵机脉宽与模式/堵转标记；Python 解码按 `len >= 103` 解析、旧 91 B 录包零报错回放 |
| **锁止舵机保护与 UI 交互** | 锁止卡片默认折叠 + `confirmDlg` 二次确认（互斥清理 pending 状态）；附带推杆标定抓拍便签 | 固件层 `Safety::LockOpenAllowed && !SliderMustHold` 硬门控；置顶红色一键释放按钮（快捷键 `Space`）+ 滑条选值点按钮下发（防拖动误扫） | **采纳 A+B 融合**：固件硬门控 + 前端锁止卡默认折叠与二次确认 + 置顶一键释放 + 推杆标定便签；本次**不改动 `twin.py`**，控制改动范围避免额外回归 |

---

## 2. 精确 ABI 规格

### 2.1 新增消息类型（`HostMsgType`）
- `ActuatorCmd = 0x40`（Host → MCU，固定 **10 B** 小端）
- `ActuatorAck = 0x41`（MCU → Host，固定 **10 B** 小端）
- `ActuatorReleaseAll = 0x42`（Host → MCU，固定 **0 B**）

#### `0x40 ActuatorCmdPayload`（10 B）
| 偏移 | 类型 | 字段 | 说明 |
| --- | --- | --- | --- |
| 0 | `uint8` | `target` | `1=Arm6020`, `2=LockServo`, `3=CrankServo` |
| 1 | `uint8` | `op` | `0=Release`（释放该执行器租约并原地保持）, `1=SetTarget`（限速移动到目标）, `2=StopNow`（原地保持并撤销运动） |
| 2 | `float32` | `value` | `Arm6020` 为角度 **rad**；`LockServo`/`CrankServo` 为脉宽 **µs**；`Release`/`StopNow` 忽略 |
| 6 | `float32` | `speed` | `0` 使用默认安全速度；`Arm6020` 单位 rad/s（夹紧至 `[Radians(5), kArmAutoSpeed]`）；舵机单位 µs/s（`0` 用 `kCrankPulseRate=200 µs/s`，夹紧至 `[20, 1000] µs/s`） |

#### `0x41 ActuatorAckPayload`（10 B）
| 偏移 | 类型 | 字段 | 说明 |
| --- | --- | --- | --- |
| 0 | `uint8` | `req_seq` | 对应请求帧的 `seq`（被动抢占/超时上报时为 `0`） |
| 1 | `uint8` | `target` | `0=All`, `1=Arm6020`, `2=LockServo`, `3=CrankServo` |
| 2 | `uint8` | `op` | 回显请求的 `op`（`ActuatorReleaseAll` 或被动撤销填 `0`） |
| 3 | `uint8` | `status` | `0=Ok`, `1=NotInstalled`, `2=ForbiddenMode`, `3=OutOfRange`, `4=SafetyBlocked`, `5=PreemptedByRemote` |
| 4 | `float32` | `applied_value` | 生效目标值或当前实际值（rad 或 µs） |
| 8 | `uint16` | `flags` | `bit0=arm_lease`, `bit1=lock_lease`, `bit2=crank_lease`, `bit3=crank_raw_mode`, `bit4=lock_raw_mode`, `bit5=arm_stall` |

### 2.2 `TelemetryFastPayload` 向后兼容扩展（91 B → 103 B）
在原有 91 B 后小端追加 **12 B**（总长 103 B ≤ `kStudioMaxPayload = 112` B）：
| 偏移 | 类型 | 字段 | 说明 |
| --- | --- | --- | --- |
| 91 | `uint16` | `lock_pulse_us` | 当前锁止输出脉宽 µs（未唤醒为 0） |
| 93 | `uint16` | `crank_pulse_us` | 当前推杆输出脉宽 µs（未安装/未唤醒为 0） |
| 95 | `float32` | `arm_target_rad` | 摆臂当前目标角 rad |
| 99 | `uint16` | `arm_raw` | 6020 单圈原始编码器值 `0..8191` |
| 101 | `uint8` | `actuator_lease_mask` | `bit0=arm`, `bit1=lock`, `bit2=crank` |
| 102 | `uint8` | `actuator_flags` | `bit0=crank_raw_mode`, `bit1=lock_raw_mode`, `bit2=arm_stall` |

- Python `decode_telemetry_fast(payload)`：`len(payload) >= 103` 时解析全部字段；`91 <= len(payload) < 103` 时尾部 6 项填默认 `0 / 0.0`。

---

## 3. 安全门控与遥控器优先权规则（不可放松）

1. **全局准入（任一不满足返回 `ForbiddenMode` 并清空全部租约）**：
   - `mode == Mode::Manual`（右拨杆在中 `R=M`）
   - `remote_online == true`（强制保留物理急停）
   - `fault == SafetyFault::None && !match_override && !estop`
   - `!sequence_busy && !any_axis_homing`
   - `HostPort` 会话活跃（心跳 3 s 超时自动向控制线程投递 `ReleaseAll`）
2. **执行器硬边界**：
   - **6020 摆臂**：`kArmInstalled && arm_online && arm_homed`（否则 `NotInstalled` / `SafetyBlocked`）；温度 `<= kArmBoostEndTemp`（65 °C，超温返 `SafetyBlocked`）；`value` 必须有限且 `∈ [kArmMin, kArmMax]`（`-45° ~ +50°`，越界返 `OutOfRange`）；运动走 `arm_stall_.Reset()` + `arm_.Axis().MoveTo(value, eff_speed)`，全程保持 `arm_stall_` 堵转限流。
   - **推杆舵机**：`kCrankInstalled`（否则 `NotInstalled`）；
     - 未标定（`!kCrankServoCalibrated`）：有限且 `∈ [kCrankRawPulseMin, kCrankRawPulseMax]`（`500 ~ 2500 µs`），走 `crank_raw_pulse_` 斜坡（`eff_speed` µs/s），首次唤醒**严禁调 `SetConfig`**（共用 TIM8）；
     - 已标定（`kCrankServoCalibrated`）：有限且 `∈ [kCrankPulseRetracted, kCrankRawPulseMax]`，走 `ServoPort::SetTargetPulseUs` + `ServoRamp`。
   - **锁止舵机**：
     - 脉宽范围：已标定时 `∈ [kLockPulseClosed, kLockPulseOpen]`（`1500 ~ 2000 µs`），未标定时 `∈ [kLockRawPulseMin, kLockRawPulseMax]`（`1469 ~ 2166 µs`），越界返 `OutOfRange`；
     - **防误发射硬门控**：当 `value > current_lock_pulse_us`（向张开方向移动）时，**必须**同时满足 `Safety::LockOpenAllowed(state_)` 且 `!Safety::SliderMustHold(state_)`，否则返回 `SafetyBlocked`；
     - 已标定走 `ServoPort::SetTargetPulseUs` 并同步按 `SetLock()` 语义更新 `state_.latch_state`。
3. **遥控器无条件抢占与防 `Manual()` 打架**：
   - 切离 `Mode::Manual`、遥控离线、故障、流程启动、任意轴回零、或心跳超时 → 全部租约立即清零（若原本有租约则上报 `PreemptedByRemote`）；
   - `command.arm_rate != 0` → 立即撤销 `arm` 租约，交回 `arm_.Axis().Jog(command.arm_rate)`；
   - `command.crank_rate != 0` → 立即撤销 `crank` 租约（取消未标定斜坡），交回遥控器；
   - `command.lock_rate != 0` → 立即撤销 `lock` 租约，交回遥控器；
   - **关键防打架**：当 `arm` 租约有效且 `command.arm_rate == 0` 时，`Manual()` **必须跳过** `arm_.Axis().Jog(0)`，避免打断 `MoveTo()`；`MoveTo()` 完成后可保持租约或在 `HoldPosition` 态维持直至遥控抢占或手动释放。

---

## 4. 阶段划分与改动文件

### 阶段 1：纯逻辑仲裁、脉宽反算与协议编解码（主机单测闭环）
- `dart-fw/Modules/local/DartLauncher/src/servo_ramp.hpp` / `.cpp`
  - 新增静态方法 `ServoRamp::AngleFromPulseUs(double pulse_us, double offset, double direction)`。
- `dart-fw/Modules/local/DartLauncher/src/host_protocol.hpp` / `.cpp`
  - 新增 `0x40` / `0x41` / `0x42` 消息枚举、结构体与编解码；
  - 扩展 `TelemetryFastPayload` 与 `EncodeTelemetryFast` 至 103 B。
- `dart-fw/Modules/local/DartLauncher/src/actuator_control.hpp` / `.cpp`（**新增**）
  - 实现 `ActuatorGateContext`、`ActuatorDecision`、`HostActuatorArbitrator`（校验门控、范围、锁止防误发射、超温、租约管理与遥控抢占）。
- `dart-fw/Modules/local/DartLauncher/test/host_test.cpp`
  - 覆盖 `AngleFromPulseUs` 往返精度、`0x40~0x42` 与 103 B `TelemetryFast` 编解码、全部安全门控拒绝分支、遥控抢占与租约释放。

### 阶段 2：固件硬件层适配（`ServoPort` / `HostPort` / `LauncherHardware`）
- `dart-fw/Modules/local/DartLauncher/src/hw/servo_port.hpp` / `.cpp`
  - 新增 `SetTargetPulseUs(double pulse_us, double speed_rad_s = 0)` 与 `HoldCurrent()`。
- `dart-fw/Modules/local/DartLauncher/src/hw/host_port.hpp` / `.cpp`
  - 新增互斥锁保护的单槽命令/应答邮箱（`PollActuatorCmd` / `PublishActuatorAck`），处理 `0x40` / `0x42` 帧并在 3 s 心跳超时时自动置位 `release_all`；保持 `kHostThreadStackBytes = 2048` 且避免栈上分配大缓冲。
- `dart-fw/Modules/local/DartLauncher/src/hw/launcher_hw.hpp` / `.cpp`
  - 接入 `HostActuatorArbitrator`；在 `Tick()` 10 ms 安全点先处理遥控抢占，再消费 `HostPort` 执行器命令并回传 `ActuatorAck`；
  - 在 `Manual()` 中当 `arm` 租约有效且 `command.arm_rate == 0` 时跳过 `arm_.Axis().Jog(0)`；
  - 在 1 ms 控制拍中推进未标定推杆原始脉宽上位机斜坡（当 `crank` 租约有效且 `!kCrankServoCalibrated` 时，按 `eff_speed` 向目标脉宽平滑步进，绝不调 `SetConfig`）；
  - `PublishHostSnapshot` 填充 `TelemetryFast` 新增 12 B 字段。

### 阶段 3：DartStudio 上位机协议、服务端与前端「执行器控制」面板
- `tools/dart_studio/protocol.py`
  - 新增 `0x40` / `0x41` / `0x42` 枚举、数据类与编解码；兼容解码 91 B 与 103 B `TelemetryFast`。
- `tools/dart_studio/server.py`
  - 新增 WS 指令 `actuator_cmd`、`actuator_release_all`；转发 `ACTUATOR_ACK` 至前端；在 `disconnect` 或最后一个 WS 客户端断开时自动发送 `ACTUATOR_RELEASE_ALL`。
- `tools/dart_studio/web/index.html`
  - 右侧新增 **「执行器控制」** Tab：
    - 顶部安全状态横幅 + 置顶红色 **「全部释放 / 原地保持」** 按钮（快捷键 `Space`，输入框聚焦时不触发）；
    - **GM6020 摆臂角度控制卡**：实时角度（°）、目标角（°）、`raw`、电流、温度、堵转徽章；`-45° ~ +50°` 滑块 + 精确数字框 + 速度挡位（慢 15°/s / 中 30°/s / 默认 60°/s）+ `±0.5° / ±2°` 微调 + 标定位快捷按钮（`-41.65° / -36.16° / 0° / +36.16° / +46.18°`）+ 「下发角度」「停止保持」按钮；
    - **推杆舵机脉宽控制卡**：自动根据 `actuator_flags.crank_raw_mode` 显示 `[R] 原始模式 (500~2500 µs)` 或 `已标定 (1325~2500 µs)`，滑块 + 数字框 + `±10 / ±50 µs` 微调 + 快捷按钮（`1325 / 1500 / 2150`）+ 「下发脉宽」+ **标定记录便签**（一键把当前脉宽记入收起/左取/右取/放镖栏位并可一键复制）；
    - **锁止舵机脉宽控制卡（默认折叠）**：展开后显示当前脉宽与 `Latch` 状态，`1500 ~ 2000 µs`（未标定 `1469 ~ 2166 µs`），点击下发走 `confirmDlg` 二次确认（与参数/RS485 弹窗 pending 状态互斥清理，监听 `cancel` 事件）；
  - 「实时遥测」Tab 同步展示 `Arm Raw`、`Lock µs`、`Crank µs`。
- `tools/dart_studio/test_protocol.py`
  - 补充 `0x40~0x42` 编解码、91 B 旧包兼容与 103 B 新包解码单测。

---

## 5. 验证命令与验收标准

### 5.1 离线验证命令
```powershell
# 1. DartLauncher 主机单测（-Wall -Wextra -Werror 零警告全过）
$src = (Get-ChildItem C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher\src\*.cpp).FullName
g++ -std=c++17 -Wall -Wextra -Werror -O1 -I C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher\src C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher\test\host_test.cpp $src -o C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher\build-host\host_test.exe
C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher\build-host\host_test.exe

# 2. STM32 固件构建（在 dart-fw 目录）
cmake --build --preset debug

# 3. 上位机 Python 单测
C:\Users\Lenovo\Desktop\xrobot\.venv\Scripts\python.exe -m unittest discover -s C:\Users\Lenovo\Desktop\xrobot\tools\dart_studio -p "test_*.py" -v

# 4. 前端 JS 语法检查（提取 index.html 内联脚本用 node --check）
```

### 5.2 验收标准
1. 离线单测、ARM 固件构建、`unittest` 与 JS 语法检查全部零错误通过；不改动既有 `dart_params.hpp` 开关/标定值、`twin.py` 与发射/控制核心安全状态机；不烧录、不 push、不开 PR。
2. 安全门控必过：`Powerless`/`Automatic`/遥控离线/有故障/忙/回零时返 `ForbiddenMode`；锁止张开在 `!LockOpenAllowed || SliderMustHold` 时返 `SafetyBlocked`；越界与 `NaN` 返 `OutOfRange`。
3. 遥控抢占必过：上位机控制摆臂移动或推杆斜坡途中，遥控器拨动对应摇杆或切 `R=D` 立即接管/停机，返回 `PreemptedByRemote`；心跳超时 3 s 或 WS 断开自动释放全部租约。
4. 实车台架验收（人工烧录后执行）：`R=M` 下从上位机输入 6020 目标角度平稳到位保持、输入推杆脉宽（500~2500 µs）平稳移动、实时遥测脉宽与编码器 `raw` 同步刷新。

---

## 6. 风险点与边界声明
- **禁止项**：禁止在推杆原始脉宽首次唤醒时调用 `SetConfig`（共用 TIM8 会打断锁止舵机）；禁止绕过 `Safety::LockOpenAllowed` 开锁；禁止放宽遥控器在线要求；禁止修改 `dart_params.hpp` 装配开关或标定常量；禁止 push/开 PR/自动烧录。
- **增量编译注意**：修改 `launcher_hw.hpp` 或 `host_port.hpp`（改变 `sizeof(DartLauncher)`）时，确保 `app_main.cpp.obj` 随 `cmake --build --preset debug` 一起重编，避免再次出现类尺寸不一致引发 HardFault。

> 卡住就停下汇报，不要自己乱改。

# 任务 5f 定稿方案：换弹舵机防抽搐与 6020 堵转放宽

- **状态**：已规划
- **日期**：2026-12-05
- **任务号**：5f
- **目标工作副本**：`C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher`（分支 `snapshot/local-working-copy`，在现有 5d + 换弹重装标定未提交本地改动基础上增量实施）
- **方案来源**：综合 [5f-proposal-main.md](5f-proposal-main.md)（A 版）与 [5f-proposal-planner.md](5f-proposal-planner.md)（B 版）

---

## 一、方案对比与采纳

| 编号 | 分歧点 | A 版（主对话） | B 版（planner） | 采纳结论与理由 |
|---|---|---|---|---|
| D1 | `Tick()` 中 `output_enabled` 下降沿是否冻结舵机 | 仅在 `StopMotors()` 冻结，不改 `Tick()` | 在 `Tick()` 中 `prev_output_enabled_ && !output_enabled` 无条件冻结 `lock_`/`crank_` | **融合采纳**：在 `Tick()` 下降沿增加 `&& !sequence_.Busy()` 条件再冻结舵机。既堵住手动模式下突发 `MotorOffline`/`RemoteOffline` 不经 `StopMotors()` 的盲区（B 版亮点），又避免破坏正常流程切无力暂停（`paused_ = true`）后恢复继续执行（A 版安全约束）。 |
| D2 | `LaunchSequence::Cancel()` / `Fail()` 是否放宽 `SetCrank` | 将 `if (prefetch_held_side_ != 0)` 放宽为 `if (std::isfinite(state.crank))` | 保持 `launch_sequence.cpp` 不动，仅靠硬件层 `StopMotors()` 冻结 | **采纳 A 版**：放宽为 `if (std::isfinite(state.crank))` 使纯逻辑层与硬件层语义一致，且可直接通过 `host_test.cpp` 的 `FakeIo` 回归验证；绝不调用 `SetLock` 以免误改 `latch_state`。 |
| D3 | `Manual()` 锁止未标定分支的冗余 `SetConfig`（`launcher_hw.cpp:1039`） | 未提及 | 移除 `lock_.PwmRef().SetConfig(...)`，与 `1070-1071` 行推杆未标定分支对齐 | **采纳 B 版**：消除共用 TIM8 的同类隐患，仅删 1 行。 |
| D4 | `kArmCurrentCap` 与 `kArmStallTime` 取值 | `kArmCurrentCap` `2.0 → 2.4 A`；`kArmStallTime` `2.0 → 4.0 s` | `kArmCurrentCap` 保持 `2.0 A`；`kArmStallTime` `2.0 → 3.5 s` | **采纳 B 版**：`kArmBoostCurrent = 1.6 A` 距 `2.0 A` 仍有 `0.4 A` 裕度，保持 `kArmCurrentCap = 2.0 A` 不改变 `tunable_params.cpp` 参数上限与 `SchemaHash`；`3.5 s` 兼顾防误触与热积累。 |
| D5 | 手动点动解除 `arm_stall_` 的边沿与温控门控 | 上升沿 + `temp <= kArmBoostFullTemp`（55 °C），且 `StopMotors()` 重置 | 上升沿或换向重置（无温度门控），`StopMotors()` 清点动标志 | **融合采纳**：采用 B 版的**上升沿或换向**判定 + A 版的 **`StopMotors()` 调用 `arm_stall_.Reset()`** + 温度门控 `arm_.FeedbackTemp() < kArmBoostEndTemp`（`< 70 °C` 才允许手动重置，`>= 70 °C` 保持 `0.85 A` 热保护防烧电机）。 |
| D6 | `test/host_test.cpp:2347` 硬编码 `2.1` s | 未点名具体行号 | 明确改为 `kArmStallTime + 0.1` | **采纳 B 版**：同步修复因 `kArmStallTime` 放宽导致的旧单测断言。 |

---

## 二、阶段划分与改动文件清单

### 阶段 1：清除舵机残留目标（防止取消/故障/切无力恢复时抽动）
- **`src/launch_sequence.cpp`**（第 32、99 行）：
  - `Cancel()` 与 `Fail()` 中将 `if (prefetch_held_side_ != 0) { io_.SetCrank(state.crank); }` 改为 `if (std::isfinite(state.crank)) { io_.SetCrank(state.crank); }`。
  - 不改动正常流程切无力 `paused_ = true` 分支；不在 `Cancel()`/`Fail()` 调用 `io_.SetLock(...)`。
- **`src/hw/launcher_hw.hpp` / `src/hw/launcher_hw.cpp`**：
  - `LauncherHardware` 新增私有成员 `bool prev_output_enabled_ = false;`。
  - `StopMotors(bool hold)`（第 1157-1170 行）末尾追加：
    - `lock_.HoldCurrent();`
    - `crank_.HoldCurrent();`
    - `host_crank_target_ = crank_raw_pulse_;`
  - `Tick()` 中在计算 `output_enabled` 后（第 460 行附近）：
    - 若 `prev_output_enabled_ && !output_enabled && !sequence_.Busy()`，调用 `lock_.HoldCurrent(); crank_.HoldCurrent(); host_crank_target_ = crank_raw_pulse_;`。
    - 更新 `prev_output_enabled_ = output_enabled;`。

### 阶段 2：消除共用 TIM8 重复 `SetConfig`
- **`src/hw/servo_port.hpp` / `src/hw/servo_port.cpp`**：
  - `ServoPort` 构造函数增加默认参数 `bool configure_pwm = true`：
    ```cpp
    ServoPort(LibXR::PWM &pwm, double initial, double offset, double direction,
              bool enabled = true, bool configure_pwm = true);
    ```
  - 仅在 `enabled_ && configure_pwm` 时调用 `pwm_.SetConfig({static_cast<std::uint32_t>(kServoFrequency)})`；`SetDutyCycle` 与 `Enable` 照常在 `enabled_` 时执行。
- **`src/hw/launcher_hw.cpp`**：
  - 构造初始化列表（第 172-175 行）：`lock_` 保持默认 `configure_pwm = true`；`crank_` 传入 `configure_pwm = !kLockServoCalibrated`。
  - `Manual()` 锁止未标定首次唤醒分支（第 1039 行）：移除冗余的 `lock_.PwmRef().SetConfig({static_cast<std::uint32_t>(kServoFrequency)});`（CubeMX 已初始化 TIM8 为 50 Hz）。

### 阶段 3：放宽 GM6020 摆臂堵转保护并解除手动卡死
- **`src/dart_params.hpp`**：
  - `kArmCurrentCap`：保持 `2.0 A` 不变。
  - `kArmStallCurrent`：保持 `0.85 A` 不变（满足手册持续堵转 `< 0.90 A` 与 `host_test.cpp:231-234`）。
  - `kArmBoostCurrent`：`1.2 A` → **`1.6 A`**（`static_cast<int>(1.6 / 3.0 * 16384)`，低于 6020 额定持续电流 1.62 A）。
  - `kArmStallTime`：`2.0 s` → **`3.5 s`**。
  - `kArmBoostFullTemp`：`50 °C` → **`55 °C`**（`kFetchMaxTemp` 自动跟随升至 `55 °C`）。
  - `kArmBoostEndTemp`：`65 °C` → **`70 °C`**（仍低于 `RMMotor.hpp` 75 °C 静默清零线 5 °C）。
- **`src/hw/launcher_hw.hpp` / `src/hw/launcher_hw.cpp`**：
  - `LauncherHardware` 新增私有成员 `double prev_manual_arm_rate_ = 0;`。
  - `StopMotors()` 中追加 `arm_stall_.Reset();` 与 `prev_manual_arm_rate_ = 0;`。
  - `Manual()` 中（第 1001-1003 行）在调用 `arm_.Axis().Jog(command.arm_rate)` 前：
    - 若 `command.arm_rate != 0 && (prev_manual_arm_rate_ == 0 || command.arm_rate * prev_manual_arm_rate_ < 0) && arm_.FeedbackTemp() < kArmBoostEndTemp`，调用 `arm_stall_.Reset();`。
    - 更新 `prev_manual_arm_rate_ = command.arm_rate;`。

### 阶段 4：主机单测与固件编译验证
- **`test/host_test.cpp`**：
  - 第 2347 行 `restarted.Update(kArmCurrentCap, 0, 2.1)` 更新为 `kArmStallTime + 0.1`。
  - 核对并同步其他依赖 `kArmBoostCurrent` / `kArmStallTime` 的 `ArmPlant` / `StallGuard` 测试断言（如有因 `1.6 A` 改变的预期区间，按新参数同步核验，不删安全底线断言）。
  - 新增测试：
    1. `LaunchSequence::Cancel()` 与 `Fail()` 在 `prefetch_held_side_ == 0` 且推杆运动中途，均会调用 `SetCrank(state.crank)` 冻结推杆目标。
    2. `ServoRamp::SetTarget(ramp.Value())` 后 `Done()` 为真且后续 `Step(dt)` 输出不变。

---

## 三、边界与硬约束

1. **严禁**在 `dart-fw` 中运行 `xrobot setup --update local/DartLauncher`（当前 5d + 重装标定改动仅在 `dart-fw/Modules/local/DartLauncher`，尚未同步回 `xrobot-local/DartLauncher`，运行 `xrobot setup --update` 会覆盖本地改动！）。所有代码修改与主机单测均直接在 `C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher` 下执行。
2. 不改动 `RMMotor.hpp`、不改动 `kCrankPulseRetracted` 等标定脉宽、不改动 `tools/dart_studio/`。
3. 不写防御性代码，不新增宏或动态分配，`src/` 保持零 LibXR/HAL 头文件依赖。
4. 不 `git push`、不开 PR、不烧录、不改动 `xrobot.lock`。

---

## 四、验收标准与验证命令

1. **主机单测与纯逻辑依赖检查**（在 `C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher` 执行）：
   ```powershell
   $env:PATH = "C:\Users\Lenovo\AppData\Local\Programs\Webots\msys64\mingw64\bin;" + $env:PATH
   Set-Location C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher
   $src = (Get-ChildItem src\*.cpp).FullName
   g++ -std=c++17 -Wall -Wextra -Werror -O1 -Isrc test\host_test.cpp $src -o build-host\host_test.exe
   .\build-host\host_test.exe
   Select-String -Path src\*.hpp, src\*.cpp -Pattern '#include\s*[<"](libxr|stm32|cmsis|FreeRTOS|main\.h)|#define'
   ```
   - 验收：`host_test.exe` 全部 PASS，`-Wall -Wextra -Werror` 零警告，依赖检查无输出。
2. **固件构建**（在 `C:\Users\Lenovo\Desktop\xrobot\dart-fw` 执行）：
   ```powershell
   Set-Location C:\Users\Lenovo\Desktop\xrobot\dart-fw
   cmake --build --preset debug -j 1
   Get-FileHash build\debug\DevC.elf -Algorithm SHA256
   ```
   - 验收：零错误、模块文件零新警告；因 `LauncherHardware` 新增成员改变了 `sizeof(DartLauncher)`，必须确认 `app_main.cpp.obj` 同步重编。
3. **实车验收（用户烧录后验证）**：
   - 上电瞬间 `lock_` / `crank_` 无二次脉冲打断抽搐。
   - 推杆动作中途切无力/取消/故障复位后重新使能，舵机保持原地不再抽动；正常流程暂停恢复不受影响。
   - 摆臂连续取镖与手动微调不再因 `1.2 A` 限流死锁卡住，关注温升保持 `< 65–70 °C`。

---

## 五、风险点与需人工确认处

- **热安全**：`kArmBoostCurrent` 提至 `1.6 A`、`kArmStallTime` 放宽至 `3.5 s`，若实车机械卡死长时间顶住，温升会略快于此前，由 `55–70 °C` 线性降额至 `0.85 A` 及 `RMMotor` `75 °C` 切断兜底；现场首轮试机需留意串口 `temp=`。
- **关联未改项**：若实车在收起位静止（`2500 µs`）或手动点动推杆时仍有轻微抖动，待本轮烧录确认后再单独调整 `kCrankPulseRetracted` 或手动推杆斜坡速度。
- **需人工确认**：无阻塞性未决项，按用户“堵转给大，解决”指令直接执行本定稿即可。

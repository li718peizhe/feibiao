# 任务 5i 定稿方案：推杆舵机 PWM 换口至第 1 列（TIM1_CH1 / PE9）

- **日期**：2026-12-14
- **状态**：已规划（待 worker 执行并送审 reviewer）
- **对应事项**：Orca item 24（原 item 23 取消后重建）
- **用户确认口径**：`第 1 列 (pwm_tim1_ch1, PE9) + 保持 2500 us`
- **目标工作副本**：
  - `C:\Users\Lenovo\Desktop\xrobot\dart-fw`（分支 `dart-launcher`）
  - `C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher`（分支 `snapshot/local-working-copy`，保留现有 5d / 重装标定 / 5f / 5g / 5h / `Retreating` 限流修复未提交改动，**严禁运行 `xrobot setup --update`**）

---

## 1. 背景与根因

1. 推杆舵机原占用 C 板 PWM 排针第 7 列（`pwm_tim8_ch3` / `PI7`），实车出现抽搐。核对 `Core/Src/stm32f4xx_hal_msp.c` 发现 `PI7` 被配置为 `GPIO_NOPULL` + `GPIO_SPEED_FREQ_LOW`，而第 1 列 `PE9`（`pwm_tim1_ch1`）为 `GPIO_PULLUP` + `GPIO_SPEED_FREQ_HIGH`，且与锁止舵机（`pwm_tim8_ch2` / `PI6`）彻底分离定时器。
2. 推杆迁至 `TIM1_CH1` 后，将与电磁铁继电器（`pwm_tim1_ch3` / `PE13`）共用 `TIM1`。当前构造顺序为 `lock_` → `crank_` → `magnet_`：
   - `STM32PWM::SetConfig({50})` 会将 168 MHz 定时器从 CubeMX 默认 `PSC=167, ARR=19999` 改写为 `PSC=51, ARR=64614` 并调用 `HAL_TIM_PWM_Init`；
   - 若 `crank_` 沿用旧参数 `!kLockServoCalibrated`（`false`）跳过 `SetConfig`，随后 `magnet_` 构造调用 `SetConfig({50})` 改写 `TIM1` 的 `PSC/ARR`，会导致停在 `output_enabled == false`（如遥控离线）时 `TIM1_CH1` 的 `CCR1` 仍按旧 `ARR=19999` 计算（`2500` 对应新周期仅约 `774 µs`），造成上电瞬间脉宽错乱猛转；
   - 若两者都调用 `SetConfig({50})`，则会二次 `HAL_TIM_PWM_Init` 打断已使能通道脉冲。
3. 解决方案：保持 `TIM1` 仅配置一次 50 Hz——`crank_` 启用时由 `crank_` 配 `TIM1`，`magnet_` 跳过重复 `SetConfig`；若 `crank_` 未标定/未启用，则由 `magnet_` 配 `TIM1`。

---

## 2. 改动文件与实施步骤

### 步骤 1：修改 PWM 通道绑定并重新生成 `xrobot_main.hpp`
1. **`C:\Users\Lenovo\Desktop\xrobot\dart-fw\User\RobotConfig\artisans_dart.yaml`**（第 87 行）：
   - 将 `- crank_pwm: pwm_tim8_ch3` 改为 `- crank_pwm: pwm_tim1_ch1`。
   - 其余模块与通道（`lock_pwm: pwm_tim8_ch2`、`magnet_pwm: pwm_tim1_ch3`）保持不变。
2. 更新 `C:\Users\Lenovo\Desktop\xrobot\dart-fw\User\xrobot_main.hpp`（**严禁改动 `xrobot.lock`，严禁执行 `xrobot setup` 或 `xrobot setup --update`**）：
   - 优先在 `dart-fw` 目录尝试 `xrobot gen -c User/RobotConfig/artisans_dart.yaml`；
   - **补充口径（2026-12-14）**：因既有 `xrobot.lock`（`e17b490`）与本地 `DartLauncher` HEAD（`32a5016`）存在前置漂移，若 `xrobot gen` 拒绝执行且 `DartLauncher` 构造签名未变，**直接手动等效更新 `User/xrobot_main.hpp`**，将 `XRobotMain` 形参、`dart_launcher` 实参、`XROBOT_MAIN()` 宏中的 `pwm_tim8_ch3` 替换为 `pwm_tim1_ch1`（保持形参与实参顺序严格一致），不临时或永久改写 `xrobot.lock`。
   - 核对 `User/xrobot_main.hpp`：`XRobotMain` 与 `XROBOT_MAIN()` 已将 `pwm_tim8_ch3` 替换为 `pwm_tim1_ch1` 并传入 `dart_launcher` 的 `crank_pwm` 位置；核对 `Modules/local/DartLauncher` 的 `git status` 未被覆盖。
   - `User/app_main.cpp` 已定义并 `XR_REGISTER(pwm_tim1_ch1, LibXR::PWM)`，`Core/Src/main.c`（`MX_TIM1_Init`）与 `Core/Src/stm32f4xx_hal_msp.c`（`PE9` `AF1_TIM1`、`PULLUP`、`HIGH`）均已就绪，无需修改 CubeMX 代码。

### 步骤 2：消除 `crank_` 与 `magnet_` 共用 TIM1 的 `SetConfig` 冲突
3. **`Modules/local/DartLauncher/src/hw/magnet_port.hpp` 与 `src/hw/magnet_port.cpp`**：
   - 为 `MagnetPort` 构造函数增加带默认值的参数 `bool configure_pwm = true`（与 `ServoPort` 风格一致）：
     ```cpp
     explicit MagnetPort(LibXR::PWM &pwm, bool enabled = true, bool configure_pwm = true);
     ```
   - 在 `MagnetPort::MagnetPort(...)` 中，仅当 `enabled_ && configure_pwm` 时调用 `pwm_.SetConfig({50});`；`Set(false);` 与 `pwm_.Enable();` 仍在 `enabled_` 为真时照常执行。
4. **`Modules/local/DartLauncher/src/hw/launcher_hw.cpp`**：
   - 构造初始化列表（第 172–177 行）：
     - `lock_` 保持默认 `configure_pwm = true`（现独占 `TIM8`）；
     - `crank_` 将第 6 个参数由 `!kLockServoCalibrated` 改为 `true`（`crank_` 迁至 `TIM1`，不再与 `lock_` 共用 `TIM8`）；
     - `magnet_` 改为 `magnet_(mp, kMagnetInstalled, !(kCrankInstalled && kCrankServoCalibrated))`（当 `crank_` 构造期已配置 `TIM1` 时，`magnet_` 跳过重复 `SetConfig`，既不改写 `TIM1` 周期也不打断 `TIM1_CH1` 脉冲；当 `crank_` 未启用或未标定时由 `magnet_` 完成 `TIM1` 配置，后续推杆原始脉宽首次唤醒也不调用 `SetConfig`）。
   - 更新第 1129–1130 行推杆未标定首次唤醒处的注释：写明推杆现与电磁铁共用 `TIM1`，首次唤醒不再调用 `SetConfig` 以避免重置 `TIM1`。

### 步骤 3：同步文档与参数注释（不改标定值）
5. **`Modules/local/DartLauncher/src/dart_params.hpp`**：
   - 保持 `kCrankPulseRetracted = 2500` 及所有标定参数不变。
   - 更新第 138 行与第 262 行附近注释：标明推杆舵机改为 PWM 排针第 1 列（`C1` 信号 / `B1` 5V / `A1` 地，`pwm_tim1_ch1` / `PE9`），与电磁铁（第 3 列 `pwm_tim1_ch3`）共用 `TIM1`，锁止独占 `TIM8`。
6. **`Modules/local/DartLauncher/README.md`**：
   - 更新第 22 行端口映射表中的推杆通道为 `pwm_tim1_ch1`（PWM 排针第 1 列，与第 3 列电磁铁共用 `TIM1`）。

---

## 3. 边界与红线

- **严禁**运行 `xrobot setup` / `xrobot setup --update`。
- **不改动** `kCrankPulseRetracted = 2500` 及任何机械/PID 标定值。
- **不改动** `LaunchSequence` / `ModeLogic` / `MatchFlow` / `Safety` 任何逻辑（`fault=步骤超时` 另行确认，不混入本任务）。
- **不烧录、不 `git push`、不开 PR**。
- `src/` 纯逻辑目录保持零 LibXR / STM32 / FreeRTOS 头文件依赖。

---

## 4. 验证命令与验收标准

1. **离线主机回归与纯逻辑依赖检查**（在 `C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher`）：
   ```powershell
   $env:PATH = "C:\Users\Lenovo\AppData\Local\Programs\Webots\msys64\mingw64\bin;" + $env:PATH
   $src = (Get-ChildItem src\*.cpp).FullName
   g++ -std=c++17 -Wall -Wextra -Werror -O1 -Isrc test\host_test.cpp $src -o build-host\host_test.exe
   if ($?) { .\build-host\host_test.exe }
   Select-String -Path src\*.hpp, src\*.cpp -Pattern '#include\s*[<"](libxr|stm32|cmsis|FreeRTOS|main\.h)|#define'
   ```
   - 验收：`-Wall -Wextra -Werror` 零警告通过，全量单测 PASS，纯逻辑依赖检查零输出。
2. **固件构建与哈希校验**（在 `C:\Users\Lenovo\Desktop\xrobot\dart-fw`）：
   ```powershell
   cmake --build --preset debug -j 1
   certutil -hashfile build\debug\DevC.elf SHA256
   ```
   - 验收：零错误、模块文件零新增警告；确认构建输出包含 `app_main.cpp.obj`、`magnet_port.cpp.obj`、`launcher_hw.cpp.obj` 重编；记录新 `DevC.elf` SHA-256。
3. **静态与边界核对**：
   - `git diff` 核对 `dart-fw/User/RobotConfig/artisans_dart.yaml`、`dart-fw/User/xrobot_main.hpp`、`Modules/local/DartLauncher` 改动范围严格匹配第 2 节，原有 5d/5f/5g/5h 本地改动完整保留。
4. **独立审查**：
   - 自测通过后由 worker 提交 `@reviewer` 独立审查（`worker ↔ reviewer` 自治闭环），取得 `VERDICT: APPROVED` 后回报主对话，并附上实车改线与烧录操作说明。

---

## 5. 现场接线与验收说明（烧录后由用户操作）

- **硬件改线（断电操作）**：将推杆舵机信号线从 C 板 PWM 排针**第 7 列（C7 / PI7）**换插到**第 1 列（C1 / PE9）**，保持推杆外部独立 6~7.4 V 供电及与 C 板共地（GND）可靠连接。
- **烧录前提**：烧录前按安全规程确认机构未上膛、滑块未托持未锁住发射机构。
- **实车验证**：上电后推杆应平稳停在收起位 `2500 µs` 无上电乱转/抽搐；电磁铁（第 3 列 `C3`）吸持与手动通电消磁正常；锁止舵机（第 6 列 `C6`）动作正常。

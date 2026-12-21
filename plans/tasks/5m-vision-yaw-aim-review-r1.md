# 任务 5m 视觉 yaw 增量闭环瞄准 — 独立审查报告（轮次 1）

- **审查结论**：`VERDICT: APPROVED`
- **审查轮次**：1
- **定稿路径**：`C:\Users\Lenovo\Desktop\xrobot\plans\tasks\5m-vision-yaw-aim-final.md`
- **审查对象**：`C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher`（分支 `snapshot/local-working-copy`，基线 `c0efe56`，提交 `51cc93e751e664e53f0f89bea9283060f94c40f2`，工作区干净）
- **固件构建仓**：`C:\Users\Lenovo\Desktop\xrobot\dart-fw`

## 一、独立复跑命令与结果

1. **主机测试（`-Wall -Wextra -Werror -O1`）**
   - 命令：`$env:PATH = "C:\Users\Lenovo\AppData\Local\Programs\Webots\msys64\mingw64\bin;" + $env:PATH; $src = (Get-ChildItem src\*.cpp).FullName; g++ -std=c++17 -Wall -Wextra -Werror -O1 -Isrc test\host_test.cpp $src -o build-host\host_test.exe; if ($?) { .\build-host\host_test.exe }`
   - 结果：零错零警告，`PASS: 1535009 checks`（含新增 `TestFiveM()` 全部用例）。
2. **HX711 主机测试**
   - 命令：`.\build-host\hx711_port_test.exe`
   - 结果：`PASS: 2193 HX711 checks`。
3. **纯逻辑依赖检查**
   - 命令：`Select-String -Path src\*.hpp, src\*.cpp -Pattern '#include\s*[<"](libxr|stm32|cmsis|FreeRTOS|main\.h)|#define'`
   - 结果：零输出。
4. **固件构建与产物核对**
   - 命令：`cmake --build --preset debug -j 1`
   - 结果：退出码 0，零编译错误，模块零新警告（仅既有 CMake dev/deprecation warning）。
    - `build\debug\DevC.elf` SHA-256：`0f2fa8256ef6ab7b4a3ea552e1fe7da527b86eb85e8ea1fe4238a788ed77d2d0`（独立重建，`9683272` B，`2026/12/20 19:53:48` 已由 `Get-Item` 确认；注：补记时该文件已被阶段 5 提交 `68fee8c` 的 `21:10:39` 构建覆盖，未能再次复编 `51cc93e` 校验 SHA-256 是否仍为 `0f2fa825…`）。
    - 同一干净提交两次构建 `text/data/bss` 相同（`257720/552/100552`）但 ELF SHA-256 不同（`19:42` 为 `306dec1b13d4eca25ac745f715700e10d19f9f91d6da29e498a0f59fb0e03c5a`、`19:53` 重建为 `0f2fa8256ef6ab7b4a3ea552e1fe7da527b86eb85e8ea1fe4238a788ed77d2d0`），因此镜像身份以提交 `51cc93e` + 烧录时 `build/debug/DevC.elf` 的当前 SHA-256 为准。
    - `arm-none-eabi-size`：`text 257720`, `data 552`, `bss 100552`, `dec 358824`（与 worker 报告 RAM 35568 B / FLASH 258284 B 增量口径一致）。

## 二、重编对象时间戳（`19:53` 独立重建；补记前已被阶段 5 构建覆盖，按先前复跑/主对话记录）

| 目标文件 | LastWriteTime | Size (bytes) |
|---|---|---|
| `app_main.cpp.obj` | `2026-12-20 19:53:44` | 2224288 |
| `launcher_hw.cpp.obj` | `2026-12-20 19:53:47` | 4403628 |
| `tunable_params.cpp.obj` | `2026-12-20 19:53:38` | 160416 |
| `vision_aim.cpp.obj` | `2026-12-20 19:53:39` | 131644 |

## 三、逐项核对

- **门控表达式与调用点**：`launcher_hw.cpp:555` 在 `if (state_.fault == SafetyFault::None)` 块之后、`sequence_.Tick` 之前调用 `UpdateVisionAim()`；`allow` 严格核对 `kYawInstalled`、`Homed()`、`!Homing()`、Manual/Automatic、`SafetyFault::None`、`!estop`、`(remote_online || match_override)`、`!leave_manual`、Manual 下 `Aim` 且 `yaw_rate == 0.0`、`!sequence_.Busy()`。`CommitParams` 版本变化时调用 `vision_aim_.Reset()`。
- **执行动作**：输出 `set_target` 时走 `yaw_.Axis().RampTo(out.target_rad, kVisionYawSpeed)`（`kVisionYawSpeed = kYawCenterSpeed`），非 `SetTarget` 阶跃；`SetYaw()` 保持未改动。
- **状态机与边界**：5 状态 `Disabled/WaitSettle/WaitDelay/Collect/Hold`；停稳连续 `>= 100 ms`，未停稳累计 `> 8000 ms` 置 `give_up_` 进 `Hold` 且不报故障；延迟 `Clamp(t_offset + 50, 100, 400)` ms；`Collect` 只认 `rx_ok` 变化新帧，3 帧平均，超时 `> 600 ms`；单步 `3°` 限幅，最多 3 次修正，`0.30°` 再捕获滞环；同向顶限 `|desired - yaw_target| < 1e-6` 置 `give_up_` 进 `Hold`；`gain == 0` 不驱动且 `Hold` 内不自动捕获；`aligned` 仅 `|avg| <= tolerance && direction == Center`；`direction == 0` 但超容差仍精调；离线/无目标/符号矛盾保持目标不报故障。
- **参数表**：`ParamId` 45 (`VisionYawGain`, 默认 `0.0`, 范围 `-3000..3000`, `clamp_on_oob=true`) 与 46 (`VisionAimTolerance`, 默认 `Radians(0.15)`, 范围 `0.0005..0.0175`, `clamp_on_oob=true`)，避开 5l 的 `37..44`；`ParamStore::Count() == 38 <= 48`。
- **安全红线与遥测**：未修改 `Safety`、`FireBlocker`、`SliderMustHold`、`LockOpenAllowed`、`Aimed`、`LaunchSequence`、`MatchFlow`、`ModeLogic`、`MotorAxis`；视觉不触发 `SafetyFault`；`TelemetryVision` 26 B、`TelemetryFast` 103 B、`TelemetryEvent` 50 B 与 `Dart vis` 行格式不变；3 条边沿日志均为中文短句（未标定 32 B、到位/停止 35 B）。
- **仓库边界**：未运行 `xrobot setup`/`xrobot gen`，未改 YAML/`xrobot_main.hpp`/`xrobot.lock`；外层 `dart-fw` 既有未提交项（`User/RobotConfig/artisans_dart.yaml` 修改与 `build-4g-final.log`）非本轮引入。

## 四、遗留说明与未验收项

- 未烧录、未台架、未实车；验收 D/E 待现场执行。
- `VisionAimOutput` 较定稿 3.1 额外增加 `event` 字段用于稀疏边沿日志，不参与安全与发射门控，已通过审查。
- 增益默认 `0` 为两段标定安全基线，台架标定后需按阶段 5 回写 `kVisionYawGain` 并重建。

VERDICT: APPROVED

## 附：主对话补记（2026-12-20 20:10）

- 正文第一、二节记录的 `DevC.elf` SHA-256 `306dec1b13d4eca25ac745f715700e10d19f9f91d6da29e498a0f59fb0e03c5a` 与 19:42 对象时间戳是 worker 构建结果；reviewer 19:53 独立重建后，当前 `build/debug/DevC.elf` 的 SHA-256 为 `0f2fa8256ef6ab7b4a3ea552e1fe7da527b86eb85e8ea1fe4238a788ed77d2d0`，重编对象时间为 19:53（app_main 19:53:44、launcher_hw 19:53:47、tunable_params 19:53:39、vision_aim 19:53:39）。
- 两次构建的 `text 257720 / data 552 / bss 100552` 完全一致、ELF 哈希不同（构建产物非字节级可复现）；镜像身份以提交 `51cc93e` + 烧录时 `build/debug/DevC.elf` 的当前 SHA-256 为准。审查期间核对的是同一干净提交，**VERDICT 仍为 APPROVED**（结论不变）。

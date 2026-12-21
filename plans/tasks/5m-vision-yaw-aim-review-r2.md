# 任务 5m 阶段 5（kVisionYawGain 默认值固化）— 独立审查报告（轮次 2）

- **审查结论**：`VERDICT: APPROVED`
- **审查轮次**：2（阶段 5：默认值固化）
- **定稿路径**：`C:\Users\Lenovo\Desktop\xrobot\plans\tasks\5m-vision-yaw-aim-final.md`
- **审查对象**：`C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher`（分支 `snapshot/local-working-copy`，阶段 5 前 HEAD `51cc93e751e664e53f0f89bea9283060f94c40f2`，本阶段提交 `68fee8c60f3da8c2869c6e959ab80914c5e9e9a9`，提交后 `git status --porcelain` 为空）
- **固件构建仓**：`C:\Users\Lenovo\Desktop\xrobot\dart-fw`（`HEAD e4f6f98db1db1ad6f6f7aa4dad367f82bd849468`，保留既有未提交项 `M User/RobotConfig/artisans_dart.yaml`、`?? build-4g-final.log`）

## 一、改动范围核对

`git diff --exit-code 51cc93e..68fee8c -- ':!src/dart_params.hpp' ':!test/host_test.cpp' ':!README.md'` 退出码为 `0`，仅改动以下 3 个文件（`+23 / -18`）：

1. `src/dart_params.hpp`：`kVisionYawGain` 由 `0.0` 改为 `945.0`；注释说明有符号单位（yaw 输出轴 rad / 视觉 rad）、2026-12-20 台架标定第 1 轮 + 收敛复测、理论 `949.5·cosψ≈945`、`ParamId 45` 在线可覆盖、写 `0` 冻结/未标定不驱动。`kVisionAimTolerance` 保持 `Radians(0.15)` 未改。
2. `test/host_test.cpp`：`TestFiveM()` 中 `ParamId 45` 的 `ParamDesc` 默认、`GetParam` 默认、`ResetAll` 恢复默认断言均更新为 `945.0`，并新增 `Check(Near(kVisionYawGain, 945.0), ...)`；未删弱其他断言，`gain==0` 保护与门控/延迟/新帧/限位/再捕获等用例保留。
3. `README.md`：第 447、544、547–552 行及台架步骤 2/4/5/7（第 560、562、563、565 行）同步默认 `+945`，补充 2026-12-20 台架实测（`945.1`、左/右点开收敛 `≤0.02°`、`direction=0`、离线/符号矛盾复测通过）、在线写 `0` 冻结/未标定保护及 RAM-only 说明。全仓 `grep` 未见残留旧 `VisionYawGain=0` 或默认 `0` 描述（运行时日志 `视觉瞄准: 未标定 增益=0` 与 `gain==0` 逻辑保留正确）。

## 二、独立验证结果

1. **主机测试（`-Wall -Wextra -Werror -O1`）**：零错零警告，`PASS: 1535010 checks`（较阶段 5 前 `1535009` +1，对应新增 `kVisionYawGain=945.0` 显式断言）。
2. **HX711 主机测试**：`PASS: 2193 HX711 checks`。
3. **纯逻辑依赖检查**：`Select-String -Path src\*.hpp, src\*.cpp -Pattern '#include\s*[<"](libxr|stm32|cmsis|FreeRTOS|main\.h)|#define'` 零输出。
4. **固件产物与哈希核对**（未重跑 `cmake --build`，避免覆盖当前 `21:10:39` 镜像）：
   - `build\debug\DevC.elf`：`9683272` B，`LastWriteTime 2026-12-20 21:10:39`，`certutil -hashfile` SHA-256 = `75f91797d469a36ffc98f5215a328c9feec03f3f3eb29b7fcb6a3c47a8a61ce2`（与提交报告一致）。
   - `arm-none-eabi-size`：`text 257720`, `data 552`, `bss 100552`, `dec 358824`（与阶段 5 前基线一致）。
   - 重编对象时间戳均晚于源码修改（`dart_params.hpp` `21:07:43`）：`launcher_hw.cpp.obj` `21:10:09`（4403628 B）、`tunable_params.cpp.obj` `21:10:32`（160416 B）、`vision_aim.cpp.obj` `21:10:33`（131644 B）、`app_main.cpp.obj` `21:10:38`（2224288 B）。
5. **数值核对**：`12.7388 / 0.013479 = 945.085 ≈ 945.1`；`945 * 2° = 32.99 rad ≈ 33.0 rad = 5.25 圈`；`949.5 * 2° = 33.14 rad ≈ 33.1 rad ≈ 5.275 圈`。

## 三、非阻塞提示与遗留项

- `src/tunable_params.cpp:70-80` 的 `ComputeSchemaHash()` 不含 `default_val`，故 `68fee8c` 不改变 `SchemaHash`；DartStudio 读取 `0x31 ParamInfo` 即可看到新默认值 `945.0`。
- `README.md:563` 中 `949.5 * 2°` 精确值为 `5.275` 圈（文内写约 `5.27` 圈），属轻微舍入，不阻塞。
- `DartLauncher` 远端为本地路径 `C:\Users\Lenovo\Desktop\xrobot\xrobot-local\DartLauncher`（非 GitHub 远端）；未 push、未建分支、未开 PR。
- 明确未执行：未烧录、未对本轮 `21:10:39` 镜像做台架复测、未实车验收、未重跑 `cmake --build`、未运行 `xrobot setup`/`xrobot gen`、未改 YAML/`xrobot_main.hpp`/`xrobot.lock` 及安全/流程/遥测文件。

VERDICT: APPROVED

# kVisionYawGain 标定 · 第 1 轮（2026-12-20）

- 固件：5m（DartStudio 参数表有 `kVisionYawGain` id=45、`kVisionAimTolerance` id=46 = 0.002618 rad = 0.15°；`kVisionYawGain` 初始 0）
- 遥控器：右拨杆中（手动）、左拨杆上（瞄准组），yaw 点动后松杆
- 写入：`param_set 45 = +100` → `param_ack status=OK actual=100.0`
- 单位确认：`TelemetryFast.yaw_pos` 为 yaw 轴角度，单位 **rad**（固件文本 `yaw=%.2frev` 是把该值 ÷ 2π，本次 81.719 rad = 13.006 rev；行程 43.375 rev = 272.5 rad）；`Dart vis yaw` 为 rad。

| 量 | 值 |
|---|---|
| **V0** (`Dart vis` / 0x12) | **0.047184 rad（2.7035°）**，`direction=1`（左侧） |
| **P0** (`TelemetryFast.yaw_pos`) | **81.7190 rad**（13.006 rev），`yaw_target=81.7186` |
| **V1** | **0.033705 rad（1.9312°）**，`direction=1`（左侧） |
| **P1** (`TelemetryFast.yaw_pos`) | **94.4578 rad**（15.034 rev），`yaw_target=94.4626` |
| ΔP = P1−P0 | +12.7388 rad |
| V0−V1 | +0.013479 rad（+0.7723°） |
| **gain = (P1−P0)/(V0−V1)** | **+945.1**（raw P rad / vision rad） |
| 固件日志 | `视觉瞄准: 停止 yaw=1.92deg`（t≈5.22 s，3 步后停） |
| 步进轨迹 yaw_pos (rad) | 81.719 → 86.44 → 90.67 → 94.46（3 步：每步 ~4.7 rad ≈ 0.27° 视觉误差） |
| 误差变化 | 2.7035° → 1.9312°（|V| 变小，+100 方向正确，无需反号） |

参考：几何旧值约 ±949.5，本轮实测 +945.1（差 0.5%）。
当前板子 RAM 中 `kVisionYawGain` 仍为 `100`（未写最终值，等电控确认）。

## 后续操作
- 标定读数完成后已把 `kVisionYawGain` 写回 **0**（param_ack OK），冻结视觉驱动；此时 `yaw_pos≈0.0009 rad`、`yaw_target=0`、mode=1、fault=0（yaw 已在零位附近），视觉当前无检测目标（`Dart vis st=0`）。
- 下一步等待：机械/靶对中 + `orientation_yaw` 现场重标 → 再写 `+945` 做 ±5 rev 收敛/到位验证。

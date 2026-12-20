# kVisionYawGain=+945 收敛与安全测试（2026-12-20）

条件：靶移动对中后 `yaw_pos≈0` 时视觉读数 V≈0.019°（靶在绿色十字线交点）、`dir=0`；`orientation_yaw` 仍为 `-0.0215 rad`（配置未改），`kVisionYawGain` 由 0 写入 **+945**（ack OK）；手动瞄准组、`mode=1`、`fault=0`。

## 1. 正向（左侧，dir=1）收敛 — 通过
- 摇杆点开峰值：V=**+1.899°**（+0.03315 rad），`dir=1`；`yaw_pos=-31.063 rad`（`yaw_target=-30.191`）
- 松手后约 2~3 s 固件自动回拉，日志 `视觉瞄准: 到位 yaw=0.02deg`
- 到位：V=**+0.017°**（稳定后 -0.0075°），`direction=0`，`yaw_pos≈0.38 rad`（0.06 rev），`yaw_target≈0.38`，`fault=0`
- 增益复核：ΔP=+31.44 rad，V0−V1=+0.03327 rad → ΔP/ΔV=**945.0**（与写入一致）

## 2. 反向（右侧，dir=2）收敛 — 通过
- 峰值：V=**-2.165°**（-0.03779 rad），`dir=2`；`yaw_pos=+35.046 rad`（`yaw_target=33.541`）
- 日志 `视觉瞄准: 到位 yaw=-0.01deg`
- 到位：V=**-0.0088°**，`direction=0`，`yaw_pos≈0.3926 rad`，`yaw_target≈0.3991`，`fault=0`

## 3. 停发离线保持（SIGSTOP BIAO 2.5 s）— 通过
- 离线：`Dart vis on=0 st=1 yaw=-0.0001(0.01deg) age=2378ms`；`flags=2`（ever_seen）、online/has_target 清 0
- **`yaw_target`/`yaw_pos` 保持 0.3991/0.3934 不变，`fault=0`，`mode=1`**
- SIGCONT 后：`on=1 age=88ms`，`flags=7`，yaw 不变；无故障、无异常动作

## 4. `dir_sign_mismatch` 帧（经 PTY 注入）— 通过
- 注入合法帧：`state=1 yaw=+0.060 rad (+3.44°, >2° 死区) direction=2(右)`（符号矛盾）
- 固件：`Dart vis on=1 st=1 yaw=0.0600(3.44deg) dir=2 age=18ms`；`0x12 flags=15`（含 bit3 `dir_sign_mismatch=True`）
- **`yaw_target=0.1152` / `yaw_pos=0.1167` 保持不变（只保持当前目标，不动作），`fault=0`**
- 恢复 BIAO 帧后：`yaw=0.01° dir=0 flags=7`，正常
- 备注：`kVisionDirDeadbandRad=2°`，`|yaw|≤2°` 时方向字段不参与矛盾判定（第一次 +1.72° 错向注入未被判矛盾，固件按 yaw 值正常收敛，fault=0）；正式 BIAO 的 direction 与 yaw 符号始终一致，无影响。

## 5. 当前状态 / 未完成
- 当前板子 RAM `kVisionYawGain=+945`，`mode=1 Manual, fault=0`，yaw 停在 ≈0.117 rad（V≈0.01°, dir=0），BIAO 正常在线发帧。
- 待做：目标偏移 ±280 mm（±0.64°）再捕获（需移动靶）；坏 CRC 帧测试（bridge 会先丢弃坏 CRC 帧，如需直测固件 CRC 需暂停 bridge 在 /dev/ttyACM0 注入，5k 曾测过 149 坏帧被丢弃且 inv 不涨）。

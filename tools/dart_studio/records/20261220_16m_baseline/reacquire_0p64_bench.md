# 5m 再捕获台架：±0.64°（±280 mm @25 m）单步 / 持续偏置 3 步上限 / give_up 复位

时间：2026-12-20 21:40–21:55（CST）
镜像：5m `68fee8c`（重刷后重启；DartStudio 在线调参读出 `kVisionYawGain` default=945.0, cur=945.0；`kVisionAimTolerance`=0.002618 rad=0.15°；`param_schema_hash=2350189297`；共 38 个参数）
链路：BIAO 节点（真实靶，16 m）→ `/tmp/ttyDartVision` PTY → bridge_agent（`/dev/serial/by-id/usb-QDU-Future_MainCtrl_...-if00`，重刷/重启后枚举为 ttyACM1）→ C 板 5m。测试时 SIGSTOP BIAO，在 PTY slave 以 50 Hz 写 0xA5 注入帧，结束后 SIGCONT 恢复真实 BIAO。
遥控器：右拨杆中=手动、左拨杆上=瞄准组 → `mode=1, fault=0, rc_switches=9`，`homed_mask=31, online_mask=31`。
脚本：`/tmp/inject_step_test.py`（未入库；原始轨迹已存本目录 `inject_*.json`）。

## 1. 正向 +0.64°（dir=1）单步

- 基线：`yaw_pos=0.58926, yaw_target=0.58624`
- 注入 `state=1 yaw=+0.011173 rad (+0.640°) dir=1` 0.45 s：0x12 回读 `yaw_deg=0.6402, dir=1, state=1, flags=7`，`rx_ok` 50 Hz 递增、`inv=0 crc=0`
- 固件一步：`t≈1.69 s` 起 `yaw_target` 0.5862 → **11.1447**（**ΔP=+10.5585 rad** = 945.0×0.011173；轨迹峰值 `yaw_pos=11.153`）
- 到位：`视觉瞄准: 到位 yaw=0.00deg`（t=2.96 s），`yaw_pos` 稳定 11.146、`fault=0`、`mode=1` 全程
- 数据：`inject_step_pos_0p64.json`

## 2. 反向 -0.64°（dir=2）单步

- 基线：`yaw_pos=1.9524, yaw_target=1.9598`（正向测试结束后真实 BIAO 自动回靶留下的位置，见 §4）
- 注入 `state=1 yaw=-0.011173 rad (-0.640°) dir=2` 0.45 s：0x12 回读 `yaw_deg=-0.6402, dir=2`
- 固件一步：`yaw_target` 1.9598 → **-8.5987**（**ΔP=-10.5585 rad**，轨迹最低 `yaw_pos=-8.6078`）
- 到位：`视觉瞄准: 到位 yaw=0.00deg`（t=3.14 s），`fault=0`
- 数据：`inject_step_neg_0p64.json`

## 3. 持续 +0.64°（dir=1）→ 3 步上限 / `停止`

- 基线：`yaw_pos=-0.1919, yaw_target=-0.1910`
- 持续注入 `state=1 yaw=+0.011173 rad dir=1` 14 s（0x12 持续 `yaw=0.63deg dir=1`）
- 固件 3 步，每步 **+10.5585 rad**，步间隔约 1.32 s：
  1. t≈1.73 s：`yaw_target` -0.191 → 10.3675
  2. t≈3.05 s：10.3675 → 20.926
  3. t≈4.37 s：20.926 → 31.4845
- t=5.68 s 日志 **`视觉瞄准: 停止 yaw=0.63deg`**，随后 `yaw_pos` 保持 31.486 不再动；`fault=0`
- 切回 `state=1 yaw=0 dir=0` 持续 2.5 s：t=15.46 s 日志 `视觉瞄准: 到位 yaw=0.00deg`，`yaw_pos` 仍为 31.48（保持）
- 数据：`inject_persist_pos_0p64.json`

## 4. 发现：`停止`（give_up）后的复位条件

3 步 `停止` 后，以下均**不能**让固件重新进入瞄准（`yaw_target` 保持 31.484、`yaw_pos` 保持 31.48，`mode=1 fault=0`）：

- 注入 `state=1 yaw=0 dir=0`（固件会打 `到位 yaw=0.00deg`）
- 注入 `state=0`（目标丢失）1 s / 3 s 后恢复 `state=1 yaw=-1.89° dir=2`
- 再次注入 `state=1 yaw=-0.64° dir=2` 0.45 s（0x12 确认 `yaw=-0.6402 dir=2`，电机不动；`inject_check_after_giveup.json`）
- 真实 BIAO 持续 `state=1 yaw=-1.893° dir=2 flags=7`（12.7 fps，rx_ok 12.5/s，inv=0 crc=0）10 s 以上，仍不动

**复位方法（已验证）**：遥控器**左拨杆（瞄准组）往下再往上拨一次**（右拨杆保持中=手动；mode 始终 1、fault=0）。恢复后固件立即接受真实 BIAO 的 `yaw=-1.89° dir=2`，单步将 `yaw_target` 31.484 → **0.247**（`yaw_pos≈0.245`），真实 BIAO 读数回到 `yaw≈0.00° dir=0 flags=7`，`fault=0` —— 即回到靶心保持。

另：单步测试（未触发 give_up）结束后恢复真实 BIAO，固件会自动继续对真实靶偏移做步进修正（例如正向单步后真实靶偏 ~-0.6° → 自动再走一步把 `yaw_target` 从 11.145 拉回约 1.96/0.59 rad 附近），最终仍回到靶心。

## 5. 其他观察

- 真实 BIAO 在靶偏离画面中心约 550 px（-1.89°）时，检测会间歇 `检测:✗`（`state` 帧交替 0/1），帧率在 4~13 fps 波动；同时 0x12 会短暂 `flags=2`（has_target 清零）。靶回到中心附近（0.0°）后稳定 12.7 fps、`flags=7`、`检测:✓`。不影响本次台架结论，但说明离中心 >~1.5° 时检测稳定性下降，实机大偏差捕获前建议关注。
- 整个台架 `rx_invalid=0, rx_crc_errors=0`，`fault` 全程 0。

# 2026-12-20 16 m 固定靶基线原始数据

条件：未物理对中；`orientation_yaw=-0.0215 rad (-1.23°)`（未重标）；`camera.exposure=4000`, `gain=0`；
`alignment_threshold_rad=0.002` (0.115°), `alignment_hold_threshold_rad=0.0026` (0.149°), `alignment_stable_duration=1.0 s`；
BIAO `serial.enable=true, device_name=/tmp/ttyDartVision, serial.debug=true` → bridge_agent `--vision-pty` → `/dev/ttyACM0@115200` → C 板 5k 固件。
采集窗口 12.0 s，采集时通过 DartStudio 下发了 `mute_text=false` 以恢复固件 `Dart vis` 文本输出。

文件说明（`t_rel_s` 为相对采集起点的秒数）：

| 文件 | 内容 |
|---|---|
| `ros_target_point.csv` | ROS `/camera/target_point` 每帧 yaw（`t_rel_s, yaw_rad, yaw_deg`），198 点 |
| `ros_target_detected.csv` | ROS `/target_detected` 每帧检测布尔（`t_rel_s, detected`），194/198 为 true |
| `telemetry_vision.csv` | DartStudio 解析的 C 板 `TelemetryVision (0x12)`（yaw/direction/age/rx_ok/flags 等），198 条 |
| `firmware_dart_vis.txt` | 从桥接串口流中提取的固件 `Dart vis ...` 文本行（约 1 Hz），9 行 |
| `node_tx_log.txt` | BIAO 节点 `[TX]` 日志（500 ms 限流），22 行，全部 `state=1 dir=正对` |
| `node_status_log.txt` | BIAO 节点 `[STATUS]` 每秒日志，12 行 |
| `summary.json` | 统计汇总（均值/std/峰峰/方向计数等） |

关键读数：
- ROS yaw：均值 +0.111°（+0.00194 rad），std 0.0005°，峰峰 0.0027°（min +0.1097°，max +0.1124°）
- `[TX]`：全部 `state=1`、`dir=正对`；`yaw=+0.0019~+0.0020 rad (+0.11°)`
- 固件 `Dart vis`：`on=1 st=1 yaw=0.0019(0.10deg) dir=0 dist=0 toff=0 age=8~58ms ok` 递增、`inv=0`
- `0x12`：`online=true, has_target=true, state=1, direction=0(正对), yaw_deg≈0.111, age_ms 0~40, rx_invalid=0, rx_crc_errors=0, flags=7`
- 注意：`toff=0` 即 `t_offset=0 ms`（`serial.timestamp_offset=0.0` 配置）。

## 追加：5m 再捕获台架（2026-12-20 晚，镜像 68fee8c）

| 文件 | 内容 |
|---|---|
| `reacquire_0p64_bench.md` | ±0.64° 单步再捕获、持续偏置 3 步上限、give_up 复位条件记录 |
| `inject_step_pos_0p64.json` | +0.64° dir=1 单步注入原始轨迹（TF/TV/固件日志） |
| `inject_step_neg_0p64.json` | -0.64° dir=2 单步注入原始轨迹 |
| `inject_persist_pos_0p64.json` | 持续 +0.64° 3 步后 `停止` 原始轨迹 |
| `inject_check_after_giveup.json` | give_up 后再次 -0.64° 注入不动作的验证轨迹 |

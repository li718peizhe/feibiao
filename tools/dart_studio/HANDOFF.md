# 视觉与上位机交接（DartStudio / 视觉链路）

写给接手视觉和上位机这条线的人或 AI。固件与机构那条线的交接在仓库根目录 `handoff.md`，不归这份管。这份只写：链路结构、已经验过的、没验的、坑在哪、下一步。

最后更新：2026-12-20（5m 增量闭环对齐：BIAO `alignment_hold_threshold_rad` 收到 0.0026 rad；确认相机随炮筒转是 5m 前提；镜像 68fee8c 验证默认 gain=945 + ±0.64° 再捕获台架；四发实跑完成，发现固定偏左需重标 `orientation_yaw`）。

---

## 0. 当前状态速览

| 项 | 状态 |
|---|---|
| 上游 `li718peizhe/feibiao` main | `c6f1689`（固件 5d–5k checkpoint，含 `vision_frame.*`）+ 本次提交（BIAO 相机接入、代理与侧车重连修复） |
| 小电脑 `~/feibiao` | 已同步到 `c6f1689` 及本次提交；`BIAO/` 用 `.git/info/exclude` 排除，不随仓库走 |
| BIAO 相机画面接入 DartStudio | **已实现并出帧**；默认 exposure=4000/gain=0 画面极暗（均值 16），50000/gain 10 均值 147 正常，现场待把曝光/增益写入 yaml |
| 5m 固件镜像 | 板子已刷 **68fee8c**（2026-12-20 晚重刷重启）；在线调参读出 `kVisionYawGain` **default=945.0 / cur=945.0**，`kVisionAimTolerance`=0.002618 rad；`param_schema_hash=2350189297` |
| 5m 四发实跑 | 2026-12-20 21:54–21:56 四发全部完成（4→0、无故障）；**视觉只在手动瞄准组（mode=1, L=U）步进，自动模式（mode=2）不步进**；四发均落点偏左 → 固定偏置，待按落点偏左量重标 `orientation_yaw`（见 3.13 / 第 4 节） |
| 未提交改动 | 无（BIAO 适配 4 改 + 4 新、代理修复、侧车重连修复均已提交） |

---

## 1. 链路结构

### 1.1 固件链路（5k 只读显示，已验）

```
视觉侧                     小电脑（Ubuntu）                         上位机
fake_vision.py / 真视觉  →  /tmp/ttyDartVision (PTY)  →  bridge_agent.py  →  ws://127.0.0.1:8766
                                                        ↓ 独占 /dev/ttyACM0（C 板 USB CDC，115200）
DartStudio（http 8760 / ws 8761）── connect_bridge ──────────────────────────┘
```

- `bridge_agent.py --vision-pty <path>`：独占物理串口，建 PTY 符号链接给视觉进程，用同一把写锁把视觉的 `0xA5` 帧和上位机的 `0xAA 0x55` 帧整帧原子写入串口。不加 `--vision-pty` 时行为与旧版相同（单客户端直通）。
- `--vision-pty` 依赖 `pty` 模块，**Windows 不可用**（代码里显式拒绝）。
- 协议有两套，别混：
  - 视觉→电控：`VisionPacket` 16 B，`0xA5`，布局见 `下位机开发协议文档.md` 4.1 节与 `tools/fake_vision.py`。
  - 上位机↔电控：`0xAA 0x55` Studio 帧，见 `tools/dart_studio/protocol.py`。
  - 视觉状态经固件转成 `TELEMETRY_VISION (0x12)` 二进制遥测上报，DartStudio 解码后显示 VIS 胶囊和「视觉输入」卡。

### 1.2 BIAO 相机链路（本次新增，独立于固件链路）

```
BIAO ROS 2 节点（无需 DISPLAY）                 DartStudio 后端                         浏览器
mortar_vision_node                            tools/vision_ros_source.py
  /camera/debug_image  ──rclpy 订阅──>  VisionSnapshot ──> /api/vision/stream.mjpg ──> 相机画面面板
  /tx/target_state     ─────────────>   ──> vision_biao (WS 20Hz) ──> VIS 胶囊/HUD/遥测卡/示波器
  /tx/target_position  ─────────────>
  /target_detected, /target_coordinates
```

- **完全只读**：sidecar 只订阅、不发布、不碰串口，不改变 BIAO 节点任何行为与帧率。BIAO 节点照常用 `debug.display_mode:=none` 后台跑，ROS 不依赖 `DISPLAY`。
- `tools/vision_ros_source.py`：独立线程跑最小 rclpy 执行器（`SingleThreadedExecutor.spin_once`），图像 QoS 用 `RELIABLE` 匹配发布端默认 QoS（原 `BEST_EFFORT` 在发布端重启后偶发收不到帧，已改）；JPEG 编码加 `max_width=1280`，长边等比缩放。
- `server.py`：
  - `/api/vision/frame`、`/api/vision/stream.mjpg`（MJPEG）、`/api/vision/status`（JSON）
  - WS 消息 `vision_biao`：字段与固件 `0x12` 同构（`online/ever_seen/has_target/direction/direction_name/yaw_deg/age_ms/...`），前端复用同一套显示
  - 新增命令行 `--bind`（默认 `127.0.0.1`，局域网浏览器访问用 `0.0.0.0`）、`--no-vision`（关闭 BIAO ROS 源）
  - `probe_twin()`：本机缺 `mujoco` 或 `simulation/` 时禁用 3D 面板，HTTP 端点直接 503，前端折叠面板让位给相机画面
- 前端（`web/index.html`、`web/vision.js`、`web/style.css`）：
  - 左栏顶部新增「相机画面」面板（3D 孪生之上），状态灯 / fps / 延迟 / 冻结 / 重连 / 放大（放大时隐藏孪生与示波器）
  - HUD：`STATE / YAW / DIR / DET / XYZ`
  - 顶栏 `VIS` 胶囊与遥测页「BIAO ROS 视觉源」卡片
  - 示波器「视觉 / Yaw」预设新增 `BIAO` 曲线与 `tx state`

## 2. 仓库与分支

| 位置 | 状态 |
|---|---|
| `li718peizhe/feibiao` main | `dc2ba04`（`02e0f68` 5k 只读显示 → `f33cc9e` fake_vision → `dc2ba04` v1.1 协议文档 + plans 文档） |
| 小电脑 `~/feibiao` | 已 `git merge --ff-only` 到 `dc2ba04`。**BIAO 适配的 4 个改动文件不在上游**（上游未动这四个文件，合并无冲突）：`server.py`、`web/index.html`、`web/style.css`、`web/twin.js`；另加 3 个新文件待首次提交：`tools/vision_ros_source.py`、`tools/dart_studio/web/vision.js`、`tools/dart_studio/HANDOFF.md`、`tools/dart_studio/bench_vision.py` |
| `BIAO/` | 挂在 `~/feibiao` 下，是独立的 ROS 2 工程（`fx-githup/BIAO` 远端），已用 `.git/info/exclude` 排除，不进入上游仓库 |
| `fx-githup/BIAO` | mortar 视觉 ROS 工程，**就是本次接入的视觉节点**；`BIAO/install/` 已在本机构建 |

## 3. 已验过的（2026-12-19）

### 3.1 固件 A5 解析（台架，真实串口）

板上镜像确认为 5k（`Dart vis` 行存在）。板子初始状态 `mode=0 fault=遥控器离线 darts=4 home=0 latch=0`，全程 `mode=0`，没有电机动作。

注入器 `tools/dart_studio/bench_vision.py`（单进程收发，避免 CDC 口被多进程抢），用法 `python3 bench_vision.py --seconds 8 --wave sweep`。

| 用例 | 固件 `Dart vis` 输出 |
|---|---|
| 有目标，±0.5 rad，30 Hz 扫描 | `st=1`，`yaw` 实时跟随，`dir` 随符号在 1/2 切换，稳定后 `on=1 age=20~30ms inv=0` |
| `state=0` 无目标帧 | `st=0 yaw=0.0000 dir=0`，`on=1`（在线但无目标） |
| 连续坏 CRC 149 帧 | `ok` 冻结在 741 不动、`inv=0`，超时后 `on=0` |

结论：固件 CRC 拦截生效，坏帧被静默丢弃。**`inv` 不被 CRC 错帧推高**，统计的是语义非法帧——「按 `e` 后 `inv` 递增」这个预期不成立。

### 3.2 全链路遥测（fake_vision → PTY → bridge → DartStudio）

- `online=true`、`has_target=true`、`t_offset_ms=20`、`age_ms=0~30`、`rx_invalid=0`
- `yaw_deg` 随扫描在约 ±2.4° 摆动，`direction` 与 yaw 符号一致、`dir_sign_mismatch=false`
- `rx_ok` 单调递增（窗口内 5996 → 6463）

### 3.3 停发与恢复

对假视觉 `SIGSTOP`：首个离线样本 `age_ms=710`、`online=false`；判定门限落在 **560~710 ms**，不是预期的约 200 ms。`SIGCONT` 后恢复。

2026-12-19 晚直读串口 `0x12` 遥测复测：停发后首个离线样本在约 **204 ms**（`age=300, online=false`），与固件 200 ms 超时一致；DartStudio 界面层 560~710 ms 的差异未再复测。

### 3.4 BIAO 相机接入（本次新增）

| 项 | 结果 |
|---|---|
| BIAO 包构建 | `colcon build --symlink-install` 通过（Humble，海康 MVS） |
| 话题 | `/camera/debug_image`、`/camera/target_pose`、`/camera/target_point`、`/target_coordinates`、`/target_detected`、`/tx/target_position`、`/tx/target_state` 均在发布 |
| sidecar 订阅 | `/api/vision/status` → `connected=true`，`topics={target_detected:83, debug_image:29}`，`frame_age_ms≈176` |
| 图像解码 | 2592×1944 `bgr8`，`step=7776`，数据长度 = `h*step`，解码链路正确 |
| `/api/vision/frame` | HTTP 200，`image/jpeg`，约 22 KB |
| 画面亮度（默认 4000 / gain 0） | 均值 16.4 / max 24，几乎全黑，但帧间有变化（确实在采图） |
| 画面亮度（启动参数 `camera.exposure:=20000`） | 均值 41.1 / max 60 |
| 画面亮度（启动参数 `camera.exposure:=50000 -p camera.gain:=10`） | 均值 147.0 / max 220 / p99 214，有内容不过曝 |
| 协议 / 会话单测 | `test_protocol.py` + `test_sessions.py` 共 13 项全过；`test_twin.py` 因本机无 `mujoco` 失败（预期） |

画面偏暗的判定：解码链路正确，是**默认曝光值过低**，不是相机故障。启动时 `-p camera.exposure:=...` / `-p camera.gain:=...` 覆盖有效；`ros2 param set camera.exposure` 运行时不生效（节点只在构造时写相机寄存器），正式改必须改 `BIAO/config/system_config.yaml` 后重启节点。

### 3.5 串口遥测与视觉帧注入回读（2026-12-19 晚，真实串口）

- 发 Studio 心跳后解析到 `0x02 HelloAck`、`0x10 TelemetryFast`（20 Hz）、`0x11 TelemetryEvent`、`0x12 TelemetryVision`（20 Hz），累计 390 帧 **CRC 错 0**。
- `TelemetryFast` 样例 `mode=0 fault=1`（遥控器离线）、`online_mask=31`、`homed_mask=16`、`safety_flags=0`、滑块 2.84/3.30 mm，与文本 `Dart` 行一致；RS485 拉力 `raw=18`、`n` 递增、`age=5~13 ms`。
- 灌 90 帧 `state=1` 扫角 -0.4~+0.4 rad：`0x12` 回读 yaw 0.364~0.400 跟随、`flags=0x07`（online+ever_seen+has_target）、`age=10~30 ms`、`rx_ok` 递增、`rx_invalid=0`、`rx_crc_errors=0`；灌 `state=0` 变 `flags=0x03`；停发约 204 ms 后 `online=false`。`Dart vis` 文本行同步变化。

### 3.6 靶灯实机验证（2026-12-20，`exposure=4000` 默认值）

靶子已安装并点亮，BIAO 节点 + DartStudio 后端实跑（`serial.enable=false`、`debug.display_mode=none`）：

| 项 | 结果 |
|---|---|
| 检测 | `detected=true`、`/target_detected` 连续 true，节点状态日志 `检测:✓ 目标:(485,950)r89`、FPS 15~17 |
| yaw / 方向 | `/camera/target_point` → `yaw_rad≈0.0528`（3.03°），`direction=1 左侧`，`yaw_age_ms` 3~85 ms |
| 相机画面 | 绿靶灯清晰（画面背景仍很暗，仅 LED 可见）；修复后带标注：绿色十字线（Config −0.0215 rad / Slider）、黄色目标圈、`Target: 0.053 rad (3.026 deg) [KF]`、FPS 文本 |
| `/api/vision/frame` | HTTP 200 `image/jpeg`，960×720，约 22 KB |
| `/api/vision/stream.mjpg` | multipart 推流正常（3 s 内 17 帧） |
| WS `vision_biao` | `connected=true, detected=true, has_target=true, online=true, tx_available=false, yaw_rad=0.0528, direction=1 "左侧", frame_age_ms≈200` |
| 后端 CPU | 改 JPEG 预览话题后从 ~108%（占满一核）降到 ~14–23%（单核口径） |
| 单测 | `test_protocol.py` + `test_sessions.py` 13 项仍全过 |

本次修的问题（均已提交/在工作区）：

1. **sidecar yaw 订阅错话题**：原来订 `/tx/target_position`（节点里只有旧的未使用 publisher），实际发布 yaw 的是 `/camera/target_point`（launch remap，`point.x=yaw_target_base` rad）。已同时订 `/camera/target_point`、`/target_point`、`/tx/target_position`。
2. **`debug_image` 不带标注**：节点原来在绘制前 `frame.clone()` 成 `display_frame` 再发布，画面没有十字线/目标圈/文字。已把 clone 挪到绘制完成后发布处。
3. **`target_detected_` 从未赋值**：导致 `[STATUS]` 日志总显示 `检测:✗`、监控面板目标灯常灭。已在 `detectGreenTarget` 后加 `target_detected_ = detected;`。
4. **节点新增 `/camera/debug_image_jpeg`（`CompressedImage`）**：限频 150 ms（约 6.7 fps）、长边 960、JPEG 质量 75，绘制标注后的画面直接编码发布。sidecar 优先订它（`/camera/debug_image_jpeg`、`/debug_image_jpeg`），3 s 内收不到 JPEG 才退回原始 `/camera/debug_image` 自编码（兼容未更新的节点）。
5. **`vision_biao` 消息 type 被覆盖**：`{"type":"vision_biao", **msg}` 里 `msg` 的 `type:"vision_status"` 覆盖了前者，前端收不到。已改为 `**msg` 在前、`"type":"vision_biao"` 在后。
6. **前端判定改为按 `detected`**：`serial.enable=false` 时 `/tx/target_state` 不会有消息（`tx_available=false`），原来 `has_target` 只看 `tx_state` 会一直"无目标"。现在 `has_target = tx_state==1 or detected`，胶囊/HUD 以 `detected` 为准，`TX 串口未启用` 时 HUD 明示。

### 3.7 BIAO → C 板 串口全链路（2026-12-20，真实串口）

路径：BIAO 节点 `serial.device_name=/tmp/ttyDartVision`（`serial.enable=true`、`serial.debug=true`）→ bridge_agent `--vision-pty /tmp/ttyDartVision` → `/dev/ttyACM0@115200` → C 板 5k 固件 → 回传解析。

| 段 | 实测 |
|---|---|
| BIAO 发送 | 日志 `[TX] state=1 yaw=+0.0528 rad (+3.03°) dir=左`，`串口:✓`，约 15 Hz 每帧发（无目标发 state=0） |
| C 板固件 | `Dart vis on=1 st=1 yaw=0.0528(3.02deg) dir=1 dist=0 toff=0 age=29ms ok=1110 inv=0`（`ok` 递增、`inv=0`） |
| DartStudio 桥接 | 收到 `hello_ack`（proto 1, schema 0x...）、`telemetry_fast` ~49 Hz、`telemetry_vision`：`online=true, has_target=true, yaw_deg=3.028, direction=1 左侧, age_ms=50, rx_ok=1362, rx_invalid=0, rx_crc_errors=0, dir_sign_mismatch=false, flags=7` |
| 备注 | 固件当前对视觉是**只读**（仅安全标志 bit8/bit9 和 `Dart vis` 文本），不参与控制 |

本次联调顺手修的：

- `SerialTransport.read_frames/send_bytes` 捕获 `SerialException` 并在失败时关闭链路（之前 `/dev/ttyACM0` 被别的进程占用时 DartStudio 后端直接崩栈）。
- `poll_loop` 在串口/回放中途断开时广播 `conn connected=false` 并清理 transport。
- `bridge_agent.py` 的 `serial_rx_loop`/`rx_loop`/`write_serial` 捕获串口异常并 0.5 s 重试，不再整进程崩溃。
- 坑：`sp_vision25-debug` 的 `auto_aim_debug_mpc` 及其 watchdog 会抢占 `/dev/ttyACM0`，联调前必须停掉（`run_auto_aim_debug_mpc_watchdog.sh` 会自动重启，需连 watchdog 一起停）。
- 已知缺口：`bridge_agent --vision-pty` 目前只把视觉帧写入串口、把串口 RX 转发给 WebSocket，**不回写到 PTY**，所以 BIAO 收不到 C 板的 0x5A 反馈（开环控制不依赖，影响仅 `/rx/*` 话题为空）。

### 3.8 5m 增量闭环对齐结论（2026-12-20，电控↔视觉）

- 5m 固件（视觉 yaw 增量闭环瞄准）**不改代码**；前提是**相机随 yaw 平台/炮筒一起转**（BIAO 的 `yaw` 是相对当前炮筒正前方的绝对偏差，不是两帧差分）。若相机固定在底座不转，`yaw` 恒定，5m 增量步进会把目标一路推到软限位——此前提下**不得设非 0 `VisionYawGain`**。
- 固件到位判据：`direction==0 && |avg yaw| ≤ 0.15°`（仅 `direction==0` 但 `|yaw|>0.15°` 会继续精调）。
- 视觉侧已改：`BIAO/config/detection_params.yaml` 的 `alignment_hold_threshold_rad` 从 `0.0045`（0.258°）收为 **`0.0026` rad（0.149°）**（`alignment_threshold_rad=0.002` 0.115° 不变，`alignment_stable_duration=1.0 s` 不变），重启节点已加载确认（`ros2 param get` 返回 0.0026）。改后 `direction==0 ⇒ |yaw| ≤ 0.149°`，与固件 0.15° 判据一致，不会出现 direction=0 仍被固件继续修正的滞环。
- 已验证兼容：BIAO 在 `direction=0` 时仍持续发 `state=1` 帧（固件按 `rx_ok` 新帧采样，不依赖停发）；`t_offset=0` 是配置值（固件延迟 `Clamp(t_offset+50,100,400)` → 当前 100 ms）；`yaw>0→direction=1(左)`、`yaw<0→direction=2(右)` 与固件 `dir_sign_mismatch` 一致；噪声 std 0.0046° / 峰峰 0.033° 远小于阈值。
- 现场待办（视觉/机械）：
  1. 转发射架确认画面跟着转（最高优先，决定 5m 是否可用）；
  2. 现场重标 `orientation_yaw`（当前 -0.0215 rad = -1.23°，绿色竖线对准炮筒正前方，改 `camera_calibration.yaml` 后重启节点）。
- 台架顺序（电控主导）：确认相机随转 + 重标 + hold=0.0026 → 烧 5m（`VisionYawGain=0` 安全）→ `fake_vision.py` 标定 `VisionYawGain`（`gain=-ΔP/ΔV`，旧几何参考约 ±949.5）→ 真实 BIAO 联调（先不带镖、小增益、人员避开；当前靶偏左 3.03°）→ 回写 `dart_params.hpp` 默认值重建烧录。

### 3.9 16 m 固定靶基线（2026-12-20，未物理对中）

详见 `baseline_16m_20261220.md`：12 s 采样 143 点，检测 141/143，yaw 均值 **+0.111°**、std 0.0005°、峰峰 0.0025°；`[TX]` 全部 `state=1 dir=正对`；固件 `0x12`：`online=true, has_target=true, direction=0, yaw_deg≈0.111, age 0~40ms, rx_invalid=0, rx_crc_errors=0, flags=7`。
本次同时给 BIAO 增加 `/tx/target_direction`（0 正对/1 左/2 右/255 无目标），DartStudio sidecar 优先用它，修复了 `vision_biao` 按 yaw 符号估方向与固件 `direction=0` 不一致的问题（HUD 曾显示 左侧 而固件是 正对）。

### 3.10 5m 实机标定第 1 轮（2026-12-20）

板子已是 5m（`kVisionYawGain` id45 初始 0、`kVisionAimTolerance` id46=0.002618 rad=0.15°）。遥控器把 yaw 点开到左侧 2.70° 后：V0=0.0472 rad(2.70°) dir=1，P0=81.7190 rad；写 `kVisionYawGain=+100` 后固件 3 步走到 V1=0.0337 rad(1.93°) dir=1，P1=94.4578 rad，日志 `视觉瞄准: 停止 yaw=1.92deg`；`gain=(P1-P0)/(V0-V1)=+945.1`（几何参考 ±949.5）。详见 `records/20261220_16m_baseline/gain_calibration_round1.md`。
注意：`TelemetryFast.yaw_pos` 单位是 **rad**（固件文本 `Dart ... yaw=%.2frev` 是 rad÷2π）。当前板子 RAM 中 gain 暂为 100。

### 3.11 5m 收敛/安全验证（2026-12-20，gain=+945）

- 靶对中后 yaw_pos≈0 时 V≈0.019°、dir=0（靶在十字线交点；`orientation_yaw=-0.0215` 未改）。
- 正向（左）峰值 +1.899° → 到位 +0.017°、dir=0、`到位 yaw=0.02deg`；反向（右）峰值 -2.165° → -0.0088°、dir=0、`到位 yaw=-0.01deg`；ΔP/ΔV 复核 945.0。均 fault=0。
- 停发离线保持（SIGSTOP 2.5 s）：`on=0 age=2378ms flags=2`，yaw_target/yaw_pos 不变、fault=0；恢复后 flags=7。
- 符号矛盾帧（yaw=+3.44° dir=2）：`flags=15, dir_sign_mismatch=true`，yaw_target/yaw_pos 不变、fault=0；注意 2° 死区（|yaw|≤2° 不判矛盾）。
- 详见 `records/20261220_16m_baseline/gain_convergence_tests.md`。当前 RAM gain=945。

### 3.12 5m 再捕获台架（2026-12-20，镜像 68fee8c，default gain=945）

- 重刷后板子重新枚举为 `/dev/ttyACM1`，bridge_agent 改用稳定路径 `/dev/serial/by-id/usb-QDU-Future_MainCtrl_...-if00`（原 `--port /dev/ttyACM0` 会挂在已删除的旧 fd 上刷 EIO）；BIAO 节点同步重启。
- 镜像确认：在线调参 `kVisionYawGain default=945.0 cur=945.0`（id45）、`kVisionAimTolerance=0.002618 rad`（id46）、`param_schema_hash=2350189297`、38 参。
- **±0.64° 单步再捕获**（PTY 注入，50 Hz）：正向 `+0.011173 rad dir=1` 0.45 s → 一步 **ΔP=+10.5585 rad**（=945×0.011173），`到位 yaw=0.00deg`；反向 `-0.011173 rad dir=2` → 一步 **ΔP=-10.5585 rad**，`到位 yaw=0.00deg`；均 `fault=0`、`inv=0 crc=0`。
- **持续 +0.64° 3 步上限**：3 步每步 +10.5585 rad、间隔约 1.32 s，累计 31.68 rad 后日志 **`视觉瞄准: 停止 yaw=0.63deg`**，`yaw_pos` 保持不动，`fault=0`。
- **`停止`（give_up）复位条件**：对齐帧、目标丢失 1 s/3 s、再次 ±0.64° 注入、真实 BIAO 持续 -1.89° 都不能让它重新瞄准；**遥控器左拨杆（瞄准组）往下再往上拨一次**（mode 保持 1）即复位，固件立刻按真实 BIAO `yaw=-1.89° dir=2` 一步把 `yaw_target` 31.484 → 0.247，回到靶心保持（真实 `yaw≈0.00° dir=0 flags=7`）。
- 观察：真实 BIAO 在靶偏中心约 550 px（-1.89°）时检测间歇 ✗（4~13 fps 波动、0x12 短暂 `flags=2`）；回到中心附近稳定 12.7 fps/`flags=7`。靶距离 16 m。
- 详见 `records/20261220_16m_baseline/reacquire_0p64_bench.md` 及同目录 `inject_*.json`（原始轨迹）。

### 3.13 5m 视觉自动瞄准 + 四发实跑（2026-12-20 21:54–21:57，16 m 靶）

- 操作方式：自动模式（R=U）四发流程；每发后切手动瞄准组（L=U）做视觉对中（mode 2→1→2），装填流程在切回自动后继续。
- 四发均完成：开火时间 21:54:42 / 21:55:18 / 21:55:53 / 21:56:26，`shot_number` 1→4，`darts 4→3→2→1→0`，`shot_pitch_mm` 39/57/73/73；最终 `step=空闲, darts=0, latch=2, home=1, fault=无故障`。全程无 `故障:`、无 `fail_step`、无 `视觉瞄准: 停止`，`tx_drops=0, rx_crc_errors=0, inv=0`。
- 开火瞬间视觉 `yaw`：-0.02 / -0.02 / +0.01 / +0.02°（四发都是视觉对中状态）。
- **自动模式（mode=2）不执行视觉步进**：第 1 发后视觉 `yaw=-0.42° dir=2` 持续约 6 s，`yaw_target` 仍为 0.245 不动；切到手动瞄准组（mode=1）后才步进。第 1、2 发后各一次单步对中：`T 0.245→-6.527`（Δ=-6.7713 rad ≈945×0.410°）、`T -6.526→-12.546`（Δ=-6.0192 rad ≈945×0.365°），均 `到位 yaw=0.00/-0.01deg`。
- 第 3 发后手动窗口（21:56:00–10）出现多次小步进：`T -12.546→-8.489→-12.361→-17.045→-17.907→-13.951`（每步约 ±4 rad ≈ ±0.24°，净 -1.405 rad），同期 BIAO 帧流断续（0x12 `flags=2`、`age_ms` 最大 ~2020 ms，BIAO FPS 2~18 波动、检测间歇 ✗，yaw 在 -0.06°→+0.25° 跳变）；之后稳定 `到位 yaw=-0.12deg`（21:56:29，开火后）。疑似丢帧/KF 暂态触发连续步进，**无故障/停止**，建议电控确认固件是否应对丢帧/未稳定加门限。
- **每发瞬间 BIAO 帧流短暂中断 0.3~1.8 s**（flags=2、age 300~1800 ms）；不影响开火瞬间帧。
- **落点**：四发飞镖均偏左（开火时视觉均已在容差内，残差 ≤0.15°≈4 cm@16 m）。判定为**固定偏置**（绿线/相机零线 vs 实际炮筒发射轴），不是 gain/步进问题；待操作手给出平均偏左 cm 后按第 4 节第 2 条修正 `orientation_yaw`（向左偏 δ → `orientation_yaw` 更负 δ）。
- 运行后：21:57:15 遥控器关闭 → `故障:遥控器离线`（mode 0 fault 1），非发射故障；21:57:34→21:57:50 靶像左移约 0.62~0.77°（yaw -0.12°→+0.65°），炮筒 `yaw_pos=-13.951` 未动（可能现场移靶/收靶，待确认）；之后 BIAO 检测间歇 ✗、帧率 4~18 fps 波动。
- 详见 `records/20261220_16m_baseline/salvo_4shot_vision_20261220.md`、`salvo_4shot_monitor_20261220.log/.json`。

## 4. 没验的 / 待确认

1. **相机是否随 yaw 转**：台架已间接证实（yaw 走 3×0.64° 后真实靶像右移 556 px ≈ 1.92°，回程后又回中心），现场仍建议实物确认一次。
2. **`orientation_yaw` 重标（阻塞项，四发实跑已确认落点偏左）**：当前 -0.0215 rad（-1.23°）。四发均开火时视觉 `|yaw|≤0.03°` 却全部落点偏左 → 固定偏置。修正：16 m 平均偏左 d cm ⇒ δ=d/100/16 rad，`orientation_yaw` 改为 `-0.0215 - δ`（例：偏左 5/10/15/20 cm ⇒ 0.179°/0.358°/0.537°/0.716° ⇒ 约 -0.0246 / -0.0278 / -0.0309 / -0.0340 rad），改 `BIAO/config/camera_calibration.yaml` 后重启 BIAO 节点；`kVisionYawGain=945` 不动。也可机械对齐相机/绿线与炮筒轴线。**待操作手提供平均偏左 cm / 四发一致性**；改后需试打一发验证方向（若过头偏右则回调）。
3. **曝光/增益最终值**：默认 4000/gain 0 下环境很暗但绿靶灯清晰可检测（50000/gain 10 背景正常），现场按实际光线把 `BIAO/config/system_config.yaml` 的 `camera.exposure` / `gain` 定下来后重启节点。
4. **浏览器页面目视确认**：相机面板、VIS 胶囊配色、孪生折叠布局只测了 HTTP/WS 口径，未目视确认。
5. **`/tx/target_state` 只在串口打开时发布**：`serial.enable: false` 时 `tx_available=false`、`tx_state` 恒 0；`has_target` 由 `detected` 兜底。串口启用后 5k 线上已验证 `Dart vis`/0x12 一致（见 3.7）。
6. **25 m 亮度/HSV/曝光**：几何与 `min_area=440` 余量够（估算 r≈57 px），但实际检测需现场调曝光确认。
7. **Bad CRC 的 Studio 口径未复测**：`rx_crc_errors` 首读就是 298，来源没解释（可能是启动期 CDC 噪声）。要在该计数器口径下单独灌坏帧，确认它真的递增。
8. **按键路径未验**：`p` / `e` / `s` 只在 `sys.stdin.isatty()` 时可用；重定向或后台运行读不到键。台架按这些键必须前台手按。
9. **板上镜像版本**：已确认为 **5m 68fee8c**（重刷后重启，`kVisionYawGain` default=945.0 生效，见 3.12）；5k/5j 实车验收（四发半自动、蜂鸣器、`fail_step`）仍待做；坏 CRC 帧直测仍未做（bridge 会先过滤，5k 台架已覆盖）。
10. **bridge 不回写 0x5A**：BIAO `/rx/*` 话题为空；5m 开环步进不依赖；若 v2.0 闭环/诊断需要再给 bridge 加回写。
11. **自动模式（mode=2）不跑视觉闭环**：实测第 1 发后 `yaw=-0.42°` 在自动模式持续 6 s，`yaw_target` 不动；必须切手动瞄准组（mode=1, L=U）才步进。因此“四发连发 + 视觉自动瞄准”目前是：每发后切手动对中 → 切回自动继续装填/发射（发间约 35 s）；若要全自动追瞄需电控把视觉闭环接入自动/发射流程，并确认视觉丢帧/暂态保护（3.13 第 3 发后的 ±4 rad 摆动）。
12. **BIAO 帧流不稳 + 发射瞬间短暂断流**：BIAO FPS 会在 2~18 波动（检测间歇 ✗、0x12 `flags` 2/7 切换，age 最大 ~2 s）；每发开火瞬间也有 0.3~1.8 s 断流。视觉对中依赖连续帧，实车前需排查相机 USB/供电/CPU 或重启节点恢复；固件侧建议对“未稳定/丢帧”不步进。

## 5. 坑

1. **固件 5k 视觉源码已上传（`c6f1689`）**：`vision_frame.{hpp,cpp}`、`host_protocol`、`host_port`、`launcher_hw`、`host_test`、`README` 已在仓库。`VisionTracker` 按 C 板毫秒时钟 `elapsed <= 200 ms` 判在线；`rx_invalid` 只在字段非法（CRC 已过）时增加，CRC/同步错误走 `TelemetryVision.rx_crc_errors`。板上镜像与 `c6f1689` 的对应关系需另记。
2. **本机全局代理（已修）**：`http_proxy/https_proxy/all_proxy=http://127.0.0.1:7890`，`no_proxy` 里的 `127.*` 通配 `websockets`/`curl` 不识别。现 `transport.py:139` 已传 `proxy=None`，`test_sessions.py` / `test_twin.py` 改用 `ProxyHandler({})` 和 `proxy=None`，DartStudio 连本地桥不再走代理，不用再 `env -u`；`curl` 仍需 `--noproxy '*'` 或把 `127.0.0.1,localhost` 加进 `no_proxy`。
3. **端口冲突**：本机 8760/8761 可能被别的 DartStudio 实例占着（曾见 `python3 -m tools.dart_studio.server --bind 127.0.0.1`，cwd `~/feibiao`）。台架前先查：`ss -ltn | grep -E '8760|8761|8766'`。启动失败表现为旧实例返回 404（`/api/vision/*` 是新端点）。
4. **`mujoco` 未安装**：本机 twin 不可用；本次已加 `probe_twin()`，后端自动禁用并在前端折叠 3D 面板，不再抛栈影响连接与遥测。
5. **一个串口只能一个进程独占**：桥接启动后别再用 `cat /dev/ttyACM0` 或 DartStudio 直连串口；多进程抢 CDC 会互相把对方读空。BIAO 节点开 `serial.enable: true` 时也独占 `/dev/ttyACM0`，与桥接冲突，二选一。
6. **BIAO 节点改参数需重启**：`camera.exposure` / `gain` / HSV 等只在构造时读入，`ros2 param set` 无效。改 `BIAO/config/*.yaml` 后重启进程。
7. **BIAO 节点重启**：SIGTERM 后日志打印“安全关闭完成”但进程可能不退出（卡在 SDK 线程），需要再 SIGKILL；启动新实例前确认旧进程已退。另外原图像订阅用的 `BEST_EFFORT` 在发布端重启后偶发收不到帧（`target_detected` 正常、`debug_image` 不再涨），改 `RELIABLE` 后连续 6 次重启均恢复；若再现先重启 DartStudio 恢复。
8. **刷机/复位后串口会重新枚举**：C 板重刷后 `/dev/ttyACM0` 变 `/dev/ttyACM1`，旧 bridge 仍挂在已删除 fd 上不断 `Input/output error`；`bridge_agent.py --port` 改用 `/dev/serial/by-id/usb-QDU-Future_MainCtrl_QDU-Future-MainCtrl-3F0055000A50485939373620-if00`，重刷后需重启 bridge + BIAO 节点（旧 PTY 失效）。
9. **固件 `视觉瞄准: 停止`（3 步 give_up）只能靠瞄准组开关复位**：对齐帧/丢目标/继续注入都不能让它重新步进，必须左拨杆（瞄准组）下→上拨一次；复位后固件会按当前真实 BIAO yaw 立即走一步（大偏置时是一步到位的大行程，注意软限位 ±20.6875 rev）。
10. **视觉闭环只在手动瞄准组生效**：自动模式（mode=2）下即使 `|yaw|>0.30°` 持续也不步进；连发流程要视觉修正必须在发间切 mode=1/L=U。另 BIAO 帧流会断续（FPS 2~18、开火瞬间断流 0.3~1.8 s），断续期注入/真实 yaw 暂态可能引起多次 ±4 rad 小步进（见 3.13）。

## 6. 台架复现

### 6.1 固件链路（桥接）

```bash
cd ~/feibiao

# A：桥接（独占串口）
python3 tools/dart_studio/bridge_agent.py --port /dev/ttyACM0 --vision-pty /tmp/ttyDartVision

# B：DartStudio（在 tools/ 下启动；本地代理已在 transport.py 用 proxy=None 绕过）
cd tools && python3 -m dart_studio.server
# 打开 http://127.0.0.1:8760，连接方式选「桥接」，地址 ws://127.0.0.1:8766

# C：假视觉（必须前台终端，否则按键无效）
python3 tools/fake_vision.py --port /tmp/ttyDartVision --wave sweep
```

看三处：顶栏 `VIS` 胶囊由灰变绿；「视觉输入」卡 `yaw` 在扫、`t_offset` 是几十毫秒；C 终端 `p` 停发后胶囊转离线。

### 6.2 BIAO 相机链路

```bash
# 1) 构建（首次或改 C++ 后）
cd ~/feibiao/BIAO && source /opt/ros/humble/setup.bash
colcon build --symlink-install --packages-select mortar_vision_system

# 2) 启动视觉节点（无需 DISPLAY）
source install/setup.bash
ros2 launch mortar_vision_system mortar_vision.launch.py
#   后台/无声运行：display_mode 在 config/system_config.yaml 里设 none

# 3) 启动 DartStudio（不要和 bridge_agent 同时抢 /dev/ttyACM0）
cd ~/feibiao
source /opt/ros/humble/setup.bash
python3 -m tools.dart_studio.server --bind 127.0.0.1
#   局域网浏览器访问用 --bind 0.0.0.0；不需要相机画面加 --no-vision

# 4) 自检
curl -s --noproxy '*' http://127.0.0.1:8760/api/vision/status
curl -s --noproxy '*' -o /tmp/f.jpg -w '%{http_code} %{content_type}\n' http://127.0.0.1:8760/api/vision/frame
```

打开的页面里左栏顶部就是「相机画面」；若一直占位符，先看 `status` 的 `connected` / `frame_age_ms` / `error`。

## 7. 下一步（按顺序）

1. **修落点偏左（当前阻塞项）**：拿到 16 m 平均偏左 cm → 按第 4 节第 2 条改 `orientation_yaw`（或机械对齐）→ 重启 BIAO → 对中试打 1 发确认方向/量，必要时微调。
2. **确认四发实跑遗留**：多步摆动是否为固件丢帧保护缺失（电控确认）；自动模式是否需要接视觉闭环；BIAO 帧流断续（发射瞬间断流 0.3~1.8 s）排查相机 USB/供电并复测。
3. 现场确定 `BIAO/config/system_config.yaml` 的 `camera.exposure` / `gain` 并写入（默认 4000/gain 0 过暗）；25 m 距离验证检测与曝光。
4. 坏 CRC 帧直测（可选，需停 bridge 从串口注入）；5k/5j 实车验收（四发半自动、蜂鸣器、`fail_step`）。
5. 在浏览器里目视确认相机面板、VIS 胶囊和孪生折叠布局，再单独复测 `crc_err` 增量。
6. `tools/dart_studio` 可加 `requirements.txt`；`fake_vision.py` 按键改成同时支持 tty 和后台（未做）。

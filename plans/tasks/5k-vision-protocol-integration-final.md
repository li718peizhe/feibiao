# 任务 5k 定稿方案：视觉协议 v1.1 修订 + 电控侧视觉帧接入 + DartStudio 视觉状态显示

- **日期**：2026-12-15
- **任务号**：5k
- **状态**：已规划
- **对应事项**：Orca item 28
- **依据方案**：
  - A 版（主对话）：`plans/tasks/5k-proposal-main.md`
  - B 版（planner）：`plans/tasks/5k-proposal-planner.md`
- **目标工作副本**：
  - 固件模块：`C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher`（分支 `snapshot/local-working-copy`，基线 `32a5016` + 未提交工作副本，含 5d、换弹重装标定、5f、5g、5h、5i、5j；**保留现有未提交改动，严禁执行 `xrobot setup` / `xrobot setup --update`，严禁改 `xrobot.lock`**）
  - 固件外层：`C:\Users\Lenovo\Desktop\xrobot\dart-fw`（分支 `dart-launcher`，HEAD `e4f6f98`；本次不改 YAML / BSP / `xrobot_main.hpp`）
  - 上位机：`C:\Users\Lenovo\Desktop\xrobot\tools\dart_studio`（非 Git 目录；已上传到 `li718peizhe/feibiao` main `b3feb9e`）
  - 协议文档：`C:\Users\Lenovo\Desktop\xrobot\plans\`（上游原件 `C:\Users\Lenovo\Downloads\电控通信协议.md` 不动）

---

## 1. 方案对比与采纳

| 分歧点 | A 版（主对话） | B 版（planner） | 采纳结论与理由 |
|---|---|---|---|
| 修订文档命名 | `plans/vision-protocol-v1.1-20261215.md` | `plans/vision-protocol-v1.1.md` | **采纳 B 版**，文件名简洁，与 v1.0 原文件并存；v1.0 不删，Downloads 原件不动 |
| 示例 1 的 yaw 主向量 | 用 `5F B5 32 3D`（0.04363 rad）为主，注精确 2.5° 为 `C2 B8 32 3D` | 用精确 2.5°=`0.04363323f` → `C2 B8 32 3D` 为主，注字面 `0.04363f` → `5F B5 32 3D`，并给出 CRC `9A 8A` | **采纳 B 版**：精确 2.5° 做主线，文档同时列出两种字节与各自 CRC（`C2 B8 32 3D`→`9A 8A`；`5F B5 32 3D`→`8F 74`），避免二义；两个示例都要给完整 16 B 校验帧 |
| 视觉遥测消息 | 28 B `VisionStatus 0x12` 字段（timestamp/online/state/direction/distance_mode/yaw/age/ok/crc/stamp/off） | 26 B `TelemetryVision 0x12`，字段更全（加 `rx_invalid`、`dir_sign_mismatch` 标志、距离模式、state 等），并仅复用 `TelemetryFast::safety_flags` 空闲的 bit8/bit9 表示视觉在线/有目标 | **采纳 B 版**：26 B 布局更紧凑且包含诊断信息；`TelemetryFast` 103 B / `TelemetryEvent` 50 B 长度不变，不与 5e 计划冲突，旧录包兼容 |
| 视觉帧字段校验与诊断 | 解码后直接使用 | `DecodeVisionFrame` 校验帧头、CRC、`state<=1`、`direction<=2`、`distance_mode<=2`、`isfinite(yaw)` 且 `|yaw|<=π+1e-4`；失败不刷在线并计 `rx_invalid`；`VisionTracker` 支持毫秒回绕、`age_ms` 饱和、`dir_sign_mismatch` 诊断 | **采纳 B 版**：串口属外部输入，边界校验符合代码规范；诊断位只上报不改变控制/安全 |
| `0x12` 推送节奏 | 固定 10 Hz | 100 ms 周期心跳 + 收到新帧且距上次 ≥50 ms 时最多 20 Hz 上报 | **采纳 B 版**：有目标时更新更及时，静态时 10 Hz 心跳足够 |
| 小电脑 `/dev/ttyACM0` 单口共用 | 只列为风险待现场确认，未给方案 | `bridge_agent.py` 新增可选 `--vision-pty`：独占物理串口，PTY 给视觉进程，视觉 `0xA5` 帧与 DartStudio `0xAA 0x55` 帧用同一写锁整帧原子写入；默认不启用、完全向后兼容 | **采纳 B 版**：解决真实冲突且默认零影响；按可选功能实现并补单测；现场若视觉组改用 UDP/Socket 入口，再等价替换 |
| `HostFrameParser` 抗孤立 `0xA5` | 未提 | 可选：`buf_[0]==0xA5 && count_>=2 && buf_[1]>1` 时提前丢首字节重同步（`state` 合法仅 0/1），并补单测防误杀 | **采纳 B 版**：避免孤立 `0xA5` 噪声让紧随的短 Studio 帧等待凑满 16 B；必须带单测验证合法视觉帧不被误丢 |
| `OnMonitor` 视觉行 | `Dart vision ok= bad= state= yaw= age=` | `Dart vis on=%d st=%u yaw=%.4f(%.2fdeg) dir=%u dist=%u toff=%u age=%ums ok=%u inv=%u`，非静音且各短行 20 ms 间隔 | **采纳 B 版**：字段更全、格式明确；遵守 STDIO 128 B 缓冲和 `%s` 非空约束 |
| DartStudio 显示 | 右侧「视觉」信息卡 | 顶栏状态胶囊 `VIS`（离线/无目标/锁定带角度/符号告警）+「实时遥测」页「视觉输入 (0xA5)」卡片 + 示波器「视觉 / Yaw」预设 | **采纳 B 版**：用户以后只能看 DartStudio，顶栏胶囊一眼可知视觉是否在线，卡片看细节，示波器看抖动/延迟 |
| 台架工具 `fake_vision.py` | 基础发帧 + `--selftest` | 增加 `--dry-run`、`--send-mode always/detected`、`--wave fixed/sweep/toggle`、`--inject-noise`（坏 CRC/噪声）、键盘交互（`s/[/]/p/e/n/q`） | **采纳 B 版**：台架能覆盖在线→离线→噪声自恢复全链路 |
| 阶段划分 | 5 阶段（文档/纯逻辑/固件适配/上位机/工具） | 5 阶段（同上，附字段表、验收命令、风险表、后续路线） | **采纳 B 版结构**，按上表合并 A 版判据与 B 版细节 |

---

## 2. 背景与现场核查结论

- 视觉和 Linux 小电脑已上车；用户自己的电脑不能再接 C 板串口，以后看状态只能用运行在小电脑上的 DartStudio。
- 视觉组协议 v1.0 原文：`plans/vision-protocol-v1.0-20261031.md`（与 `Downloads\电控通信协议.md` 同文）。用户指出的 4 类问题：
  1. 示例 1 十六进制多处有误（yaw `6D E0 07 3F` 实为 0.5308 rad；t_offset `00 64` 实为 25600 ms；timestamp `00 12 34 56` 实为 1446253056 而非 1446048256；两例均未给 CRC）。
  2. `detected` 模式（无目标不发包）与“>100 ms 无数据视为异常”的自相矛盾。
  3. 示例接收代码 `read(16)` 无帧同步，丢 1 字节永久错位；必须逐字节滑窗找 `0xA5` + CRC16-Modbus。
  4. 单字节 `0xA5` 帧头无 len/cmd_id/seq；yaw 是增量角，电控尚未回传当前 yaw。
- 代码核查：
  - `libxr_config.yaml` 的 `terminal_source` 已为空；`app_main.cpp` 将 `STDIO::read_/write_` 指向 `usb_otg_fs_cdc`（Linux 小电脑为 `/dev/ttyACM0`）。`usart1` 已给 RS485 拉力变送器，早期“日志挪 UART1”的方案已过时，本任务不改 BSP/YAML。
  - `src/host_protocol.{hpp,cpp}` 的 `HostFrameParser` 已在同一串口做 `0xAA 0x55` Studio 帧与 `0xA5` 16 B 视觉帧的滑窗解复用并校验 CRC16-Modbus（`VisionFrameRaw`、`VisionFrames()`、`CrcErrors()` 已有）；`HostPort::ThreadMain` 收到 `Result::Vision` 目前直接丢弃。
  - `tools/dart_studio/protocol.py` 的 `HostFrameParser` 已识别 `vision` 帧；`server.py` 的 `poll_loop` 中 `if kind != "studio": continue` 丢弃 vision；UI 无视觉显示。
  - `TelemetryFastPayload` 当前 103 B（`kStudioMaxPayload=112` 只剩 9 B），`TelemetryEventPayload` 50 B（5e 拟扩至 62 B）；故新增独立 `0x12` 消息而不扩现有结构。
  - yaw 已装（M2006，CAN2），双端回零；`kYawMax=12°`、`kYawRadius=0.6045`；视觉 yaw 方向/比例与固件对应尚未上车标定。

---

## 3. 任务范围与红线

范围：**协议勘误对齐 + 电控只读接入 + 上位机可见 + 小电脑单口复接（可选） + 台架可测**。5 个阶段：

1. 协议文档修订 → `plans/vision-protocol-v1.1.md`
2. 固件纯逻辑 → `src/vision_frame.{hpp,cpp}`、`src/host_protocol.{hpp,cpp}`、`test/host_test.cpp`
3. 固件适配层 → `src/hw/host_port.{hpp,cpp}`、`src/hw/launcher_hw.{hpp,cpp}`、`README.md`
4. DartStudio 显示与小电脑单口复接 → `tools/dart_studio/{protocol,server,bridge_agent,test_protocol,test_sessions}.py`、`web/index.html`
5. 台架工具 → `dart-fw/Modules/local/DartLauncher/tools/fake_vision.py`

红线（明确不做）：
- **不接入 yaw 闭环/自动瞄准**：不调用 `SetYaw()`，不改 `Aimed()`，不把视觉偏差叠加到任何轴目标。
- **不接入安全/发射状态机**：视觉离线、无目标、CRC 错、方向矛盾**绝不触发 `SafetyFault`**，不阻塞手动/半自动/连发/3c 比赛流程。
- **不改 16 B 视觉上行线格式**（与视觉组未达 v2.0 前保持兼容）；**不实现电控→视觉下行帧**（只在文档附录给 v2.0 草案）。
- **不改 `TelemetryFast`（103 B）与 `TelemetryEvent`（50 B）长度**；不改 BSP / CubeMX / `artisans_dart.yaml` / `libxr_config.yaml` / `twin.py` / `yaw_geometry.*` / `xrobot.lock`；不跑 `xrobot setup --update`；不改 `Downloads\电控通信协议.md`；不 git commit/push（除非用户另行要求）。

---

## 4. 分阶段改动要点

### 阶段 1：协议文档 `plans/vision-protocol-v1.1.md`（新增；保留 v1.0 原件）

1. 修正示例 1/2 字节与 CRC：
   - 示例 1 有目标、向左 2.5°：`yaw = 2.5° = 0.04363323f` → 小端 `C2 B8 32 3D`（若按文档字面 `0.04363f` 则 `5F B5 32 3D`）；`t_offset=100 ms` → `64 00`；`timestamp` `00 12 34 56` = 1446253056。完整帧 `A5 01 C2 B8 32 3D 01 00 00 12 34 56 64 00 9A 8A`（CRC=0x8A9A，小端 `9A 8A`）。字面 0.04363 版本完整帧 `A5 01 5F B5 32 3D 01 00 00 12 34 56 64 00 8F 74`（CRC=0x748F）。
   - 示例 2 无目标：`A5 00 00 00 00 00 00 00 00 12 34 56 00 00 58 87`（CRC=0x8758，小端 `58 87`）。
   - 附勘误表（v1.0 错值 → 正确值）。
2. 发送模式与超时：推荐并明确 **`send_mode: "always"`**（无目标照常按帧率发 `state=0, yaw=0.0f` 作为心跳）；电控按 C 板本地时钟 `age_ms > 200 ms` 判离线（替代 100 ms）；说明 `detected` 模式下无帧不能当掉线。
3. 接收参考代码：改为**逐字节滑窗找 `0xA5` + 满 16 B 验 CRC16-Modbus + 失败丢首字节重同步**的状态机；补字段有效性边界（`state∈{0,1}`、`direction∈{0,1,2}`、`distance_mode∈{0,1,2}`、`isfinite(yaw)` 且 `|yaw|<=π`）；说明 `yaw` 增量语义与 `direction` 仅辅助核对正负号。
4. 补“单口共存说明”（C 板 USB CDC 同时承载 `0xAA 0x55` 与 `0xA5`；小电脑复接拓扑）与附录 v2.0 演进草案（双字节帧头 + `ver/cmd_id/seq/len` + 电控下行反馈帧，列为待视觉组会签，不在本轮实现）。

### 阶段 2：固件纯逻辑（纯 C++17，不引用 LibXR/HAL/FreeRTOS，无堆/异常/宏）

新增 `src/vision_frame.{hpp,cpp}`：
- 常量：`kVisionTimeoutMs = 200`、`kVisionYawAbsLimit = float(kPi)+1e-4f`、`kVisionDirDeadbandRad = float(Radians(2.0))`。
- 类型：
  ```cpp
  enum class VisionDirection : uint8_t { Center = 0, Left = 1, Right = 2 };
  enum class VisionDistanceMode : uint8_t { Normal = 0, Near = 1, Far = 2 };
  struct VisionFrame { uint8_t state=0; float yaw_rad=0.0f; VisionDirection direction=VisionDirection::Center;
                       VisionDistanceMode distance_mode=VisionDistanceMode::Normal;
                       uint32_t timestamp_ms=0; uint16_t t_offset_ms=0; };
  struct VisionSnapshot { bool online=false, ever_seen=false, has_target=false, dir_sign_mismatch=false;
                          VisionFrame frame{}; uint16_t age_ms=0xFFFFu; uint32_t rx_ok=0, rx_invalid=0; };
  ```
- `bool DecodeVisionFrame(const std::array<uint8_t,16>& raw, VisionFrame& out)`：校验帧头、CRC16-Modbus、字段边界；失败不改写 `out` 返回 false。
- `std::array<uint8_t,16> EncodeVisionFrame(const VisionFrame&)`（主机测试/工具用）。
- `class VisionTracker`：`bool OnRawFrame(raw, uint32_t now_ms)`（合法更新 latest/last_rx/ever_seen/rx_ok；非法只 ++rx_invalid 不续命）；`VisionSnapshot Snapshot(uint32_t now_ms) const`（无符号差值兼容回绕；`online = ever_seen && elapsed <= 200`；`has_target = online && state==1`；`age_ms` 饱和 0xFFFF；`dir_sign_mismatch = has_target && ((yaw > 2° && direction==Right) || (yaw < -2° && direction==Left))`）。

修改 `src/host_protocol.{hpp,cpp}`：
- `HostMsgType` 新增 `TelemetryVision = 0x12`；`safety_flags` 注释补 `bit8=vision_online, bit9=vision_has_target`（结构/编码仍严格 103 B）。
- 新增 `TelemetryVisionPayload` 与 `EncodeTelemetryVision`（固定 26 B 小端）：

| 偏移 | 字段 | 类型 | 说明 |
|---:|---|---|---|
| 0..3 | `board_ms` | uint32 | C 板发送时毫秒 |
| 4..7 | `yaw_rad` | float | 最近有效视觉帧 yaw 增量 |
| 8..11 | `vision_ts_ms` | uint32 | 最近有效帧 timestamp_ms |
| 12..13 | `t_offset_ms` | uint16 | 最近有效帧 t_offset |
| 14..15 | `age_ms` | uint16 | 帧龄，未收到/饱和 0xFFFF |
| 16..17 | `rx_ok` | uint16 | 有效帧计数低 16 位 |
| 18..19 | `rx_invalid` | uint16 | 字段非法帧计数低 16 位 |
| 20..21 | `rx_crc_errors` | uint16 | HostFrameParser 累计 CRC/同步错误数低 16 位 |
| 22 | `flags` | uint8 | bit0=online, bit1=ever_seen, bit2=has_target, bit3=dir_sign_mismatch |
| 23 | `state` | uint8 | 0/1 |
| 24 | `direction` | uint8 | 0/1/2 |
| 25 | `distance_mode` | uint8 | 0/1/2 |

- `HostFrameParser`：可选在 `buf_[0]==kVisionMagic && count_>=2 && buf_[1]>1` 时提前丢首字节重同步（`state` 合法仅 0/1）；保持合法视觉帧/Studio 帧行为不变，必须补单测覆盖（帧内含 `0xA5`/`0xAA 0x55`、孤立 `0xA5` 后紧跟短 Studio 帧、粘包/逐字节拆包）。

`test/host_test.cpp` 新增 `TestFiveK()` 并注册到 `main()`：
1. 修订版示例 1（`C2 B8 32 3D ... 9A 8A`）与示例 2（`... 58 87`）精确解码 + `EncodeVisionFrame` 往返字节一致；另验 `5F B5 32 3D ... 8F 74`；
2. 坏帧头/坏 CRC/NaN/Inf/`yaw=±3.5`/`state=2`/`direction=3`/`distance_mode=3` 全部拒收且不改写输出；
3. `VisionTracker`：未收到时 `online=false, ever_seen=false, age_ms=0xFFFF`；收帧后 `online=true, age=0`；200 ms 仍在、201 ms 离线；ms 回绕（如 `0xFFFFFF9C -> 0x10`）；非法帧不续命只增 `rx_invalid`；`dir_sign_mismatch` 正反用例；
4. `HostFrameParser` 噪声/粘包/拆包/孤立 `0xA5` 压测；
5. `EncodeTelemetryVision` 精确 26 B 布局；`EncodeTelemetryFast` 仍 103 B、`EncodeTelemetryEvent` 仍 50 B。

### 阶段 3：固件适配层

`src/hw/host_port.{hpp,cpp}`：
- 新增 `LibXR::Mutex vision_mutex_;`、`VisionTracker vision_tracker_{};`、`uint32_t last_vision_tx_ms_=0; uint32_t last_sent_vision_ok_=0;`；新增 `VisionSnapshot GetVisionSnapshot(uint32_t now_ms)`（加锁返回）。
- `ThreadMain` 中 `Result::Vision` → 加 `vision_mutex_` 调 `vision_tracker_.OnRawFrame(vision_frame.bytes, now_ms)`（不再丢弃）。
- `session_active_` 时发 `TelemetryVision`：距上次发送 ≥100 ms 周期心跳，或收到新帧（`rx_ok != last_sent_vision_ok_`）且距上次 ≥50 ms（最高 20 Hz）；`rx_crc_errors` 取 `parser_.CrcErrors()` 低 16 位。栈沿用 `kHostThreadStackBytes = 2048` 不加新大数组。

`src/hw/launcher_hw.{hpp,cpp}`：
- `PublishHostSnapshot` 里 `vis = host_port_.GetVisionSnapshot(fast.timestamp_ms)`，置 `fast.safety_flags` bit8=online、bit9=has_target（先确认没人占用这两位的断言/解码，更新对应单测）。
- `OnMonitor()` 非静音时在 RS485 行之后等 20 ms 再查静音，打印一行：
  `Dart vis on=%d st=%u yaw=%.4f(%.2fdeg) dir=%u dist=%u toff=%u age=%ums ok=%u inv=%u\r\n`（参数用 `vis.online/state/yaw_rad/(yaw_rad*180/kPi)/direction/distance_mode/t_offset_ms/age_ms/rx_ok/rx_invalid`）。
- 不改 `Tick()` 控制循环、`Safety`、`LaunchSequence`、`MatchFlow`、执行器输出。

`README.md`：补视觉只读接入说明、`Dart vis` 行字段、`TelemetryVision 0x12`、`fake_vision.py` 用法。

### 阶段 4：DartStudio（`tools/dart_studio/`）

- `protocol.py`：`MsgType.TELEMETRY_VISION = 0x12`；`VisionFrame` dataclass + `build_vision_frame` / `decode_vision_frame`（帧头/CRC/字段边界校验）；`TelemetryVision` dataclass + `decode_telemetry_vision`（格式 `<IfIHHHHHBBBB` = 26 B，短包抛 `ValueError`，属性 `online/ever_seen/has_target/dir_sign_mismatch`）；方向/距离名称表。
- `server.py`：`_dispatch_studio` 增加 `TELEMETRY_VISION` 分支（`len>=26`）→ `decode_telemetry_vision` → 广播 `{"type":"telemetry_vision", **asdict, "yaw_deg":..., "online":..., "ever_seen":..., "has_target":..., "dir_sign_mismatch":..., "direction_name":..., "distance_name":...}`；录包/回放沿用现有 `StudioFrame` 机制自动支持 `0x12`。
- `bridge_agent.py`：可选 `--vision-pty <path>`（默认空，不启用时与旧行为一致）。启用时独占打开物理串口；`pty.openpty()` 建 raw PTY 并在路径建符号链接（0666，退出清理）；视觉进程连到该 PTY，`vision_rx_loop` 用 `HostFrameParser` 提取完整 16 B `0xA5` 帧，`ws_tx_loop` 收到的字节同样切出完整 `0xAA 0x55` 帧，两者用同一 `serial_write_lock` 整帧原子写物理串口；物理串口收到的字节透明广播给 WebSocket 客户端，不回灌视觉 PTY（避免塞满缓冲）。拆出纯逻辑帧切分辅助函数供单测。
- `web/index.html`：顶栏 `.status-strip` 加 `<span class="pill" id="bVision">`：离线灰显 `VIS 离线`；在线无目标 `VIS 无目标`；在线有目标绿显 `VIS 锁定 +2.50°`（`dir_sign_mismatch` 标黄加 `!符号`）。右侧「实时遥测」页新增「视觉输入 (0xA5)」卡片：在线/目标状态、Yaw（rad 与 °）、方向/距离模式（矛盾提示）、`vision_ts_ms`、`t_offset_ms`、`age_ms`、`ok/invalid/crc_err` 统计；示波器加第 3 组预设「视觉 / Yaw」推 `vis_yaw_deg`、`vis_t_offset_ms`、`vis_age_ms`、`yaw_pos`；断开时复位胶囊与卡片缓存。
- 测试 `test_protocol.py` / `test_sessions.py`：`test_vision_frame_vectors`（两示例往返、坏 CRC/非法 state/NaN 拒收）、`test_telemetry_vision_decode`（26 B 字段/标志/短包）、`test_dispatch_telemetry_vision`（0x12 广播字段完整）、`test_bridge_frame_demux_atomic`（视觉 `0xA5` 半包与 Studio `0xAA 0x55` 并发不交错破坏）。

### 阶段 5：台架工具 `dart-fw/Modules/local/DartLauncher/tools/fake_vision.py`

参照 `fake_referee.py` 风格（标准库为主，串口用 pyserial，兼容 Linux/Windows）：
- `--selftest`（验证两示例字节/CRC、1 bit 坏帧拒收、滑窗抗噪声/半包/粘包）；`--dry-run`（打印 16 B hex 与字段）；`--port`、`--fps 30`、`--send-mode always|detected`、`--wave fixed|sweep|toggle`、`--yaw-deg 2.5`、`--t-offset 20`、`--inject-noise`（随机噪声/坏 CRC）；运行期键盘 `s` 切有/无目标、`[`/`]` 步进 yaw、`p` 暂停（测 200 ms 离线）、`e` 注入坏 CRC、`n` 注入噪声、`q` 退出。

---

## 5. 验收标准与验证命令

> 构建必须 `-j 1`；因 `HostPort`/`LauncherHardware` 尺寸变化，必须确认 `app_main.cpp.obj` 重编。

1. **主机单测 + HX711 + 纯逻辑依赖检查**：
   ```powershell
   $env:PATH = "C:\Users\Lenovo\AppData\Local\Programs\Webots\msys64\mingw64\bin;" + $env:PATH
   Set-Location C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher
   $src = (Get-ChildItem src\*.cpp).FullName
   g++ -std=c++17 -Wall -Wextra -Werror -O1 -Isrc test\host_test.cpp $src -o build-host\host_test.exe
   if ($?) { .\build-host\host_test.exe }
   g++ -std=c++17 -Wall -Wextra -Werror -O1 -Isrc -Isrc\hw -Itest\hx711_stubs test\hx711_port_test.cpp src\hw\hx711_port.cpp -o build-host\hx711_port_test.exe
   if ($?) { .\build-host\hx711_port_test.exe }
   Select-String -Path src\*.hpp, src\*.cpp -Pattern '#include\s*[<"](libxr|stm32|cmsis|FreeRTOS|main\.h)|#define'
   ```
   标准：`host_test.exe`（含 `TestFiveK()`）与 `hx711_port_test.exe` PASS，纯逻辑依赖检查零输出。
2. **固件构建**：
   ```powershell
   Set-Location C:\Users\Lenovo\Desktop\xrobot\dart-fw
   cmake --build --preset debug -j 1
   if ($?) { Get-FileHash build\debug\DevC.elf -Algorithm SHA256 }
   ```
   标准：零错、模块新增代码零新警告；日志确认 `app_main.cpp.obj`、`host_protocol.cpp.obj`、`vision_frame.cpp.obj`、`host_port.cpp.obj`、`launcher_hw.cpp.obj` 重编；记录新 ELF SHA-256 与 RAM/FLASH。
3. **DartStudio**：
   ```powershell
   Set-Location C:\Users\Lenovo\Desktop\xrobot
   .\.venv\Scripts\python.exe -m unittest discover -s tools\dart_studio -p "test_*.py" -v
   node --check tools\dart_studio\web\scope.js
   .\.venv\Scripts\python.exe -c "import re, pathlib, subprocess, tempfile; html = pathlib.Path('tools/dart_studio/web/index.html').read_text(encoding='utf-8'); js = re.findall(r'<script>([\s\S]*?)</script>', html)[-1]; p = pathlib.Path(tempfile.gettempdir()) / 'dart_studio_inline_check.js'; p.write_text(js, encoding='utf-8'); subprocess.run(['node', '--check', str(p)], check=True)"
   ```
   标准：全部 `test_*.py` PASS（含新增视觉用例）；`scope.js` 与 `index.html` 内联脚本 `node --check` 通过。
4. **台架工具自检**：
   ```powershell
   Set-Location C:\Users\Lenovo\Desktop\xrobot
   .\.venv\Scripts\python.exe dart-fw\Modules\local\DartLauncher\tools\fake_vision.py --selftest
   .\.venv\Scripts\python.exe dart-fw\Modules\local\DartLauncher\tools\fake_vision.py --dry-run --wave fixed --yaw-deg 2.5 --count 2
   ```
   标准：`--selftest` 返回 0；`--dry-run` 输出与修订版示例 1 一致。
5. **文档**：`plans/vision-protocol-v1.1.md` 两示例 hex 用 Python `struct`+CRC 复算与文字完全一致；含 always 模式、200 ms 离线、滑窗状态机、单口共存、v2.0 附录。
6. **台架/上车实测（待用户烧录后）**：小电脑启动 `bridge_agent.py --port /dev/ttyACM0 --vision-pty /tmp/ttyDartVision`，同时 DartStudio 与 `fake_vision.py --port /tmp/ttyDartVision --wave sweep`；验证胶囊/卡片/示波器更新、暂停约 200 ms 变离线、注入坏帧 `crc_err` 递增后自恢复、无任何电机动作/蜂鸣/SafetyFault；再对接真实视觉（`send_mode: always`、设备指向 PTY），核对 `yaw/direction/t_offset/rx_ok/rx_crc_errors` 与视觉 `[TX]` 日志一致、`dir_sign_mismatch=0`。

---

## 6. 风险点与需人工确认处

| 编号 | 风险 / 待确认 | 处置 |
|---:|---|---|
| R1 | 小电脑 `/dev/ttyACM0` 单口共用方式 | 默认按 `bridge_agent.py --vision-pty` 帧级复接实现（可选、默认关闭）；若视觉组改走本地 UDP/Socket 入口再等价替换；现场确认接线/进程 |
| R2 | 视觉端能否切 `always` 模式 | 文档明确推荐；若坚持 `detected`，则 5k 只显示“近期有目标帧”，不用于掉线判断 |
| R3 | 视觉程序实际发出的字节序 | 需视觉组给 2~3 帧真实 hex + 日志；若 `t_offset` 显示几万 ms 即可定位视觉端也写成了大端 |
| R4 | 帧头可扩展性与下行帧是否升 v2.0 | 本任务不改 16 B 上行、不做下行；只写附录草案，待视觉组会签 |
| R5 | yaw 坐标系/相机安装/机械标定 | 5k 只展示视觉 yaw 并提示 `dir_sign_mismatch`，不驱动 yaw；作为后续瞄准任务前置标定 |
| R6 | `sizeof(DartLauncher)` 变化导致增量构建踩坑（5c 前车之鉴） | 必须 `-j 1` 并核对 `app_main.cpp.obj` 重编；`HostPort` 线程栈保持 2048 B |
| R7 | 规则 S22 禁止车上无线 | 比赛时 DartStudio/bridge 在小电脑本机运行；无线桥接只用于实验室 |

---

## 7. 后续任务路线（不在 5k 内）

1. 视觉真帧验证与 yaw 标定（真实 hex、相机安装刚体、光轴对零、16 m/25 m 抖动与 `t_offset`、`YawGeometry` 与视觉正负号映射）。
2. 视觉闭环瞄准与随机固定目标集成（停稳→等延迟→多帧滤波→限幅修正→复核；仅 `tgt=2` 启用；离线/无目标降级策略需用户定；对应 `rules-2027-dart.md` 五.12 步骤 5）。
3. 视觉协议 v2.0 与电控→视觉下行帧（会签后另立项）。
4. 独立并行：5j 烧录实车验收；5e 皮筋稳定性监测实施；DartStudio 3D 孪生 yaw 方向修正。

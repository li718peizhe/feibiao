# 任务 5k：视觉协议修订与电控视觉帧接入（B 版实施方案）

- **日期**：2026-12-15
- **任务号**：5k
- **状态**：已规划
- **基线提交**：
  - `dart-fw`（分支 `dart-launcher`）：`e4f6f98db1db1ad6f6f7aa4dad367f82bd849468`
  - `dart-fw/Modules/local/DartLauncher`（分支 `snapshot/local-working-copy`）：`32a5016ed562243e653e73202dc0b1e3c14b895a` + 未提交工作副本（含 5d、换弹重装标定、5f、5g、5h、5i、5j）
  - `tools/dart_studio/`：非 Git 托管目录（当前含 5d 执行器控制与 103 B `TelemetryFast` 兼容）

---

## 0. 背景与现场架构核查结论

1. **物理链路现状（核查 `app_main.cpp`、`libxr_config.yaml`、`artisans_dart.yaml`）**：
   - C 板 `libxr_config.yaml` 中 `terminal_source` 已为空，LibXR 交互终端未挂载到 USB；`app_main.cpp` 将 `STDIO::read_ / write_` 指向 `usb_otg_fs_cdc`（VID `0x1D50` / PID `0x6199`，Linux 小电脑侧为 `/dev/ttyACM0`）。
   - `usart1` 已在 4g/5c 分配给 RS485 双站拉力变送器（`tension_uart: usart1`），`usart3` 为 DBUS 遥控器，`usart6` 为裁判系统。因此 `plans/rules-2027-dart.md` 早期笔记中“先把日志/终端挪到 UART1”已过时，**本任务无需修改 BSP 或 YAML 配置**。
   - 固件 `HostFrameParser`（`src/host_protocol.cpp`）和上位机 `tools/dart_studio/protocol.py` 均已具备单口滑窗解复用框架（同时识别 `0xAA 0x55` DartStudio 帧与 `0xA5` 16 B 视觉帧，均使用 `ModbusCrc16`），但 `HostPort::ThreadMain()` 收到 `Result::Vision` 后当前直接丢弃，既未解码也未上报。
2. **单口共用核心约束**：
   - 视觉程序与 Linux 小电脑已上车，用户电脑不再直连 C 板 USB，后续需通过运行在小电脑上的 DartStudio（或经小电脑桥接）查看状态。
   - Linux 下若视觉进程（`mortar_vision_node`）与 DartStudio 同时直接打开 `/dev/ttyACM0`，会产生读抢占与写字节交错（破坏 `0xA5` 与 `0xAA 0x55` 帧边界）。必须在小电脑侧引入帧级复接代理，保证写入 `/dev/ttyACM0` 的每一帧原子完整。
3. **与 5e 协议演进零冲突**：
   - `kStudioMaxPayload = 112`，当前 `TelemetryFastPayload` 已占 103 B（仅余 9 B），`TelemetryEventPayload` 为 50 B 且已规划的任务 5e 拟将其尾部扩至 62 B。
   - 为避免撑爆 `TelemetryFast` 或与 5e 产生载荷偏移冲突，本方案采用**新增独立消息 `HostMsgType::TelemetryVision = 0x12`（26 B）**承载完整视觉遥测，并仅复用 `TelemetryFast::safety_flags` 空闲的 `bit8 / bit9` 表示视觉在线与锁定状态（不改变 103 B / 50 B 既有结构）。

---

## 1. 任务范围与阶段划分

本任务定位于**“协议勘误对齐 + 电控只读接入 + 上位机可见 + 单口复接 + 台架可测”**，不介入任何电机/发射控制。划分为 5 个阶段：

| 阶段 | 目标 | 交付物 |
|---|---|---|
| **阶段 1：协议文档修订** | 修正 v1.0 字节/CRC/模式矛盾与接收同步错误；留存 v1.0 原件，产出可发给视觉组会签的 v1.1 修订稿与待确认清单 | `plans/vision-protocol-v1.1.md` |
| **阶段 2：固件纯逻辑接入** | 新增视觉帧编解码与超时状态跟踪纯逻辑；新增 `0x12 TelemetryVision` 编解码；补齐 `HostFrameParser` 抗错位/噪声单测 | `src/vision_frame.{hpp,cpp}`、`src/host_protocol.{hpp,cpp}`、`test/host_test.cpp` |
| **阶段 3：固件适配层接入** | `HostPort` 消费 `Result::Vision` 并周期推送 `0x12`；`LauncherHardware` 更新 `safety_flags` 视觉位并在非静音 `OnMonitor()` 打印视觉状态行；更新模块 README | `src/hw/host_port.{hpp,cpp}`、`src/hw/launcher_hw.{hpp,cpp}`、`README.md` |
| **阶段 4：DartStudio 显示与小电脑单口复接** | `protocol.py` / `server.py` / `web/index.html` 接入 `0x12` 并显示视觉状态与曲线；`bridge_agent.py` 新增可选 `--vision-pty` 帧级复接，解决视觉与 DartStudio 共用 `/dev/ttyACM0`；补齐单测 | `tools/dart_studio/{protocol,server,bridge_agent,test_protocol,test_sessions}.py`、`tools/dart_studio/web/index.html` |
| **阶段 5：台架仿真工具与整体验证** | 新增无硬件可自检的 `fake_vision.py`（发 16 B 视觉帧、波形扫频、噪声/坏包/断流注入）；跑通主机单测、纯逻辑检查、固件构建、DartStudio 单测与 JS 语法检查 | `dart-fw/Modules/local/DartLauncher/tools/fake_vision.py` |

### 明确不做的事项（红线）
- **不接入 yaw 闭环与自动瞄准**：不调用 `SetYaw()`，不改 `Aimed()`，不叠加视觉偏差到任何轴目标。
- **不接入安全/发射状态机**：视觉离线、无目标、CRC 错误或方向符号不一致**绝不触发 `SafetyFault`**，不阻塞手动、半自动、连发或 3c 比赛流程。
- **不改变现网 16 B 视觉上行二进制格式**：与视觉组未达成 v2.0 协议变更前，严格兼容现有 16 B `0xA5` 结构。
- **不实现电控→视觉下行协议帧**：仅在文档附录给出 v2.0 需求草案，本任务不写下行发包逻辑。
- **不修改 `TelemetryFast`（103 B）与 `TelemetryEvent`（50 B）长度**：避免与 5e 冲突并 100% 兼容旧录包。
- **不修改 BSP / CubeMX / `artisans_dart.yaml` / `libxr_config.yaml` / `twin.py` / `yaw_geometry.*` / `xrobot.lock`**。
- **不执行 `xrobot setup --update`、不修改 `C:\Users\Lenovo\Downloads\电控通信协议.md` 原件**。

---

## 2. 分阶段文件清单、改动要点与数据结构

### 阶段 1：协议文档修订

- **新增文件**：`C:\Users\Lenovo\Desktop\xrobot\plans\vision-protocol-v1.1.md`（保留 `plans/vision-protocol-v1.0-20261031.md` 原样存档）。
- **修订要点**：
  1. **勘误示例 1 与示例 2 的精确字节与 CRC16-Modbus**：
     - 指出 v1.0 示例 1 三处错误：
       - `yaw` 误写为 `6D E0 07 3F`（小端 float32 实为 `0.530768 rad ≈ 30.41°`）；明确 **精准 `2.5° = 2.5 × π / 180 ≈ 0.04363323f`** 对应小端 **`C2 B8 32 3D`**，若按文档截断字面量 **`0.04363f`** 对应小端 **`5F B5 32 3D`**（修订稿统一以精准 `2.5°` 为主向量，并附注 `0.04363f` 字节对照）。
       - `t_offset` 误写为 `00 64`（小端解析为 `25600 ms`），`100 ms` 小端应为 **`64 00`**。
       - `timestamp_ms` 字节 `00 12 34 56`（小端 `0x56341200`）十进制应为 **`1446253056`**（v1.0 误写为 `1446048256`）。
     - 给出完整 16 B 校验后示例：
       - 示例 1（有目标、向左 `2.5°` = `0.04363323f`、`t_offset=100`）：`A5 01 C2 B8 32 3D 01 00 00 12 34 56 64 00 9A 8A`（CRC16-Modbus = `0x8A9A`，小端 `9A 8A`）。
       - 示例 2（无目标、`yaw=0`、`t_offset=0`）：`A5 00 00 00 00 00 00 00 00 12 34 56 00 00 58 87`（CRC16-Modbus = `0x8758`，小端 `58 87`）。
  2. **解决 `send_mode` 与超时检测矛盾**：
     - 明确推荐 **`send_mode: "always"`**（无目标时照常按帧率发 `state=0, yaw=0.0f` 作为链路心跳）；电控侧以 C 板本地单调时钟判定 **`age_ms > 200 ms`**（30 FPS 下约 6 帧余量，替代原易误报的 100 ms）为链路离线。
     - 说明若临时使用 `detected` 模式，则电控无法区分“视觉掉线”与“无目标”，严禁将无帧作为故障。
  3. **修正电控与 Python 接收参考代码**：
     - 废弃 `read(16)` + 帧头不符直接 `return` 的反例，替换为**逐字节滑窗寻 `0xA5` + 满 16 B 验 CRC16-Modbus + 校验失败丢首字节重同步**的状态机实现，并补充字段有效性边界（`state ∈ {0,1}`、`direction ∈ {0,1,2}`、`distance_mode ∈ {0,1,2}`、`isfinite(yaw)` 且 `|yaw| <= π`）。
     - 标注 `yaw` 增量语义与 `direction`（±2° 粗方位，仅辅助核对正负号）的关系。
  4. **补充串口单口共存说明与 v2.0 演进草案（附录）**：
     - 说明 C 板 USB CDC 与 DartStudio `0xAA 0x55` 单口共存及小电脑复接器拓扑。
     - 在附录列出待视觉组会签的 4 项开放问题与 v2.0 可选帧格式（双字节帧头 + `ver/cmd_id/seq/len` + 电控下行反馈帧），明确 v1.1 保持 16 B 线格式不变。

---

### 阶段 2：固件纯逻辑层（`dart-fw/Modules/local/DartLauncher/src/`）

严格遵守纯逻辑红线：不引入任何 LibXR / STM32 / CMSIS / FreeRTOS 头文件，不使用 `std::vector` / 动态内存 / 异常 / 宏；仅在外部串口输入边界做合法性检查。

#### 2.1 新增 `src/vision_frame.hpp` 与 `src/vision_frame.cpp`

- **常量定义**：
  - `constexpr std::uint32_t kVisionTimeoutMs = 200;`（C 板本地超时判定阈值，单位 ms）
  - `constexpr float kVisionYawAbsLimit = static_cast<float>(kPi) + 1e-4f;`（允许 `±π` 浮点舍入余量）
  - `constexpr float kVisionDirDeadbandRad = static_cast<float>(Radians(2.0));`（仅用于诊断 `direction` 与 `yaw` 符号是否矛盾）
- **数据结构**：
  ```cpp
  enum class VisionDirection : std::uint8_t { Center = 0, Left = 1, Right = 2 };
  enum class VisionDistanceMode : std::uint8_t { Normal = 0, Near = 1, Far = 2 };

  struct VisionFrame {
      std::uint8_t state = 0; // 0=无目标, 1=有目标
      float yaw_rad = 0.0f;   // 协议定义：左/逆时针为正，范围 [-π, π]
      VisionDirection direction = VisionDirection::Center;
      VisionDistanceMode distance_mode = VisionDistanceMode::Normal;
      std::uint32_t timestamp_ms = 0;
      std::uint16_t t_offset_ms = 0;
  };

  struct VisionSnapshot {
      bool online = false;
      bool ever_seen = false;
      bool has_target = false;
      bool dir_sign_mismatch = false;
      VisionFrame frame{};
      std::uint16_t age_ms = 0xFFFFu; // 饱和到 65535 ms，未收到过时固定 0xFFFF
      std::uint32_t rx_ok = 0;
      std::uint32_t rx_invalid = 0;
  };
  ```
- **函数与状态跟踪类**：
  - `bool DecodeVisionFrame(const std::array<std::uint8_t, kVisionFrameSize> &raw, VisionFrame &out);`
    - 校验 `raw[0] == kVisionMagic`、CRC16-Modbus 等于 `raw[14..15]` 小端值、`raw[1] <= 1`、`raw[6] <= 2`、`raw[7] <= 2`、`std::isfinite(yaw)` 且 `std::fabs(yaw) <= kVisionYawAbsLimit`。
    - 使用 `std::memcpy` 安全解小端 `float/uint32/uint16`，校验失败保持 `out` 原值返回 `false`。
  - `std::array<std::uint8_t, kVisionFrameSize> EncodeVisionFrame(const VisionFrame &frame);`
    - 供主机单测生成合法帧，保证与视觉协议字节级一致。
  - `class VisionTracker`：
    - `bool OnRawFrame(const std::array<std::uint8_t, kVisionFrameSize> &raw, std::uint32_t now_ms);`
      - 调用 `DecodeVisionFrame`；通过则更新 `latest_`、`last_rx_ms_ = now_ms`、`ever_seen_ = true`、`++rx_ok_`；字段非法则仅 `++rx_invalid_` 不刷新在线时刻。
    - `VisionSnapshot Snapshot(std::uint32_t now_ms) const;`
      - 无符号差值 `const std::uint32_t elapsed = now_ms - last_rx_ms_;`（天然兼容 32 位 ms 回绕）。
      - `online = ever_seen_ && elapsed <= kVisionTimeoutMs`；`has_target = online && latest_.state == 1`。
      - `age_ms = ever_seen_ ? static_cast<std::uint16_t>(std::min<std::uint32_t>(elapsed, 0xFFFFu)) : 0xFFFFu`。
      - `dir_sign_mismatch`：当 `has_target` 为真且 `(latest_.yaw_rad > kVisionDirDeadbandRad && latest_.direction == VisionDirection::Right) || (latest_.yaw_rad < -kVisionDirDeadbandRad && latest_.direction == VisionDirection::Left)` 时为 `true`（仅上位机诊断告警，不拒收）。

#### 2.2 修改 `src/host_protocol.hpp` 与 `src/host_protocol.cpp`

- `HostMsgType` 新增 `TelemetryVision = 0x12`。
- `TelemetryFastPayload::safety_flags` 注释补充 `bit8=vision_online, bit9=vision_has_target`（结构大小与编码仍严格为 103 B）。
- 新增 `TelemetryVisionPayload` 与编码函数 `EncodeTelemetryVision(const TelemetryVisionPayload &p, std::uint8_t *out, std::size_t out_cap)`（返回固定 **26 字节**，小端紧凑布局）：

| 偏移 | 字段名 | 类型 | 字节 | 说明 |
|---:|---|---|---:|---|
| 0..3 | `board_ms` | `uint32_t` | 4 | C 板发送该遥测时的毫秒时间戳 |
| 4..7 | `yaw_rad` | `float` | 4 | 最近有效视觉帧 `yaw` 增量（rad） |
| 8..11 | `vision_ts_ms` | `uint32_t` | 4 | 最近有效视觉帧 `timestamp_ms` |
| 12..13 | `t_offset_ms` | `uint16_t` | 2 | 最近有效视觉帧 `t_offset`（ms） |
| 14..15 | `age_ms` | `uint16_t` | 2 | 帧龄（ms，未收到或超范围饱和 `0xFFFF`） |
| 16..17 | `rx_ok` | `uint16_t` | 2 | 有效视觉帧计数（低 16 位） |
| 18..19 | `rx_invalid` | `uint16_t` | 2 | 字段非法视觉帧计数（低 16 位） |
| 20..21 | `rx_crc_errors` | `uint16_t` | 2 | `HostFrameParser` 累计 CRC/帧同步错误计数 |
| 22 | `flags` | `uint8_t` | 1 | `bit0=online, bit1=ever_seen, bit2=has_target, bit3=dir_sign_mismatch` |
| 23 | `state` | `uint8_t` | 1 | `0=无目标, 1=有目标` |
| 24 | `direction` | `uint8_t` | 1 | `0=正对, 1=左, 2=右` |
| 25 | `distance_mode` | `uint8_t` | 1 | `0=无偏差, 1=近, 2=远` |

- **关于 `HostFrameParser`**：保持单口滑窗机制不变，但在单测中重点覆盖：**帧体内部出现 `0xA5` 与 `0xAA 0x55`**、**孤立 `0xA5` 噪声紧跟 10 B 短 Studio 帧后继续来帧的自同步恢复**、**视觉帧与 Studio 帧高频交替粘包/逐字节拆包**。若验证中发现孤立 `0xA5` 导致短帧等待延迟过大，可在 `buf_[0] == kVisionMagic && count_ >= 2 && buf_[1] > 1` 时提前丢弃首字节快速重同步（同时补单测验证不误杀合法视觉帧）。

#### 2.3 修改 `test/host_test.cpp`

新增 `TestFiveK()` 并在 `main()` 中注册调用，覆盖：
1. 修订版示例 1（`A5 01 C2 B8 32 3D 01 00 00 12 34 56 64 00 9A 8A`）与示例 2（`A5 00 00 00 00 00 00 00 00 12 34 56 00 00 58 87`）精确解码与 `EncodeVisionFrame` 字节往返一致；
2. 坏帧头、坏 CRC、NaN / Inf、`yaw = ±3.5 rad`（超 `±π`）、`state=2`、`direction=3`、`distance_mode=3` 全部被 `DecodeVisionFrame` 拒绝且不改写输出；
3. `VisionTracker`：未收到过时 `online=false, ever_seen=false, age_ms=0xFFFF`；收帧后 `age_ms=0, online=true`；经过 `200 ms` 仍在线、`201 ms` 判离线；`uint32_t` 毫秒回绕（如 `0xFFFFFF9Cu -> 0x00000010u`）计算准确；字段非法帧只增 `rx_invalid` 不续命 `online`；`dir_sign_mismatch` 正反用例；
4. `HostFrameParser` 压测：随机噪声 + 帧内含 `0xA5` 的合法视觉帧 + 孤立 `0xA5` 后接短 Studio 帧 + 连续粘包与逐字节拆包；
5. `EncodeTelemetryVision` 精确 26 字节布局验证，`EncodeTelemetryFast` 保持 103 B 不变、`EncodeTelemetryEvent` 保持 50 B 不变。

---

### 阶段 3：固件适配层（`dart-fw/Modules/local/DartLauncher/src/hw/`）

#### 3.1 修改 `src/hw/host_port.hpp` 与 `src/hw/host_port.cpp`

- 成员新增：
  - `LibXR::Mutex vision_mutex_;`
  - `VisionTracker vision_tracker_{};`
  - `std::uint32_t last_vision_tx_ms_ = 0;`
  - `std::uint32_t last_sent_vision_ok_ = 0;`
- 接口新增：
  - `VisionSnapshot GetVisionSnapshot(std::uint32_t now_ms);`（加 `vision_mutex_` 返回快照，供 `LauncherHardware` 读取）。
- 接收处理：在 `HostPort::ThreadMain()` 的 `parser_.FeedByte()` 分支接入 `Result::Vision`：
  ```cpp
  } else if (res == HostFrameParser::Result::Vision) {
      LibXR::Mutex::LockGuard lock(self->vision_mutex_);
      self->vision_tracker_.OnRawFrame(vision_frame.bytes, now_ms);
  }
  ```
- 遥测发送：在 `self->session_active_` 为真时，若满足 **距离上次发送 `>= 100 ms`（10 Hz 周期心跳）** 或 **收到新视觉帧（`snap.rx_ok != last_sent_vision_ok_`）且距离上次发送 `>= 50 ms`（最高 20 Hz）**，组装 `TelemetryVisionPayload`（含 `rx_crc_errors = static_cast<std::uint16_t>(self->parser_.CrcErrors())`）并调用 `SendFrame(HostMsgType::TelemetryVision, buf.data(), n)`。
- 注意栈余量：沿用 `kHostThreadStackBytes = 2048`，编码缓冲仅 26 B，不增加额外大栈对象。

#### 3.2 修改 `src/hw/launcher_hw.hpp` 与 `src/hw/launcher_hw.cpp`

- `PublishHostSnapshot(double now)`：读取 `const auto vis = host_port_.GetVisionSnapshot(fast.timestamp_ms);`，置 `fast.safety_flags` 的 `bit8`（`vis.online`）与 `bit9`（`vis.has_target`）。
- `OnMonitor()`：在未静音文本输出时，于 RS485 状态行之后等待 `20 ms`、再查 `MuteTextMonitor()`，打印一行固定短文本（严格 `< 120 B`，无空 `%s`）：
  ```cpp
  const auto vis = host_port_.GetVisionSnapshot(LibXR::Timebase::GetMilliseconds());
  LibXR::STDIO::Printf<"Dart vis on=%d st=%u yaw=%.4f(%.2fdeg) dir=%u dist=%u toff=%u age=%ums ok=%u inv=%u\r\n">(
      static_cast<int>(vis.online), static_cast<unsigned>(vis.frame.state),
      vis.frame.yaw_rad, static_cast<float>(vis.frame.yaw_rad * 180.0 / kPi),
      static_cast<unsigned>(vis.frame.direction), static_cast<unsigned>(vis.frame.distance_mode),
      static_cast<unsigned>(vis.frame.t_offset_ms), static_cast<unsigned>(vis.age_ms),
      static_cast<unsigned>(vis.rx_ok), static_cast<unsigned>(vis.rx_invalid));
  ```
- **严守边界**：不改动 `Tick()` 控制循环、`Safety`、`LaunchSequence`、`MatchFlow` 或任何执行器输出。

#### 3.3 更新 `dart-fw/Modules/local/DartLauncher/README.md`

补充视觉 0xA5 帧只读接入说明、`Dart vis` 状态行字段含义、`TelemetryVision (0x12)` 与 `fake_vision.py` 用法。

---

### 阶段 4：DartStudio 显示与 Linux 小电脑单口复接（`tools/dart_studio/`）

#### 4.1 修改 `tools/dart_studio/protocol.py`

- `MsgType` 新增 `TELEMETRY_VISION = 0x12`。
- 新增 `VISION_DIR_NAMES = {0: "正对", 1: "左侧", 2: "右侧"}`、`VISION_DIST_NAMES = {0: "无偏差", 1: "近偏差", 2: "远偏差"}`。
- 新增 `VisionFrame` dataclass、`build_vision_frame(state, yaw_rad, direction=0, distance_mode=0, timestamp_ms=0, t_offset_ms=0) -> bytes`、`decode_vision_frame(frame: bytes) -> VisionFrame`（含帧头、CRC16-Modbus 与字段边界检查，供工具与测试复用）。
- 新增 `TelemetryVision` dataclass 与 `decode_telemetry_vision(payload: bytes) -> TelemetryVision`：
  - 格式串 `"<IfIHHHHHBBBB"`（严格 26 B，`len(payload) < 26` 抛 `ValueError`）。
  - 便捷属性：`online`（`flags & 1`）、`ever_seen`（`flags & 2`）、`has_target`（`flags & 4`）、`dir_sign_mismatch`（`flags & 8`）。

#### 4.2 修改 `tools/dart_studio/server.py`

- `_dispatch_studio` 增加 `MsgType.TELEMETRY_VISION`（`len(sf.payload) >= 26`）分支：
  - 调用 `decode_telemetry_vision(sf.payload)`；
  - 广播 JSON：
    ```python
    {
        "type": "telemetry_vision",
        **dataclasses.asdict(tv),
        "yaw_deg": math.degrees(tv.yaw_rad),
        "online": tv.online,
        "ever_seen": tv.ever_seen,
        "has_target": tv.has_target,
        "dir_sign_mismatch": tv.dir_sign_mismatch,
        "direction_name": VISION_DIR_NAMES.get(tv.direction, str(tv.direction)),
        "distance_name": VISION_DIST_NAMES.get(tv.distance_mode, str(tv.distance_mode)),
    }
    ```
- 录包/回放：现有 `poll_loop()` 自动将所有 `StudioFrame`（含 `0x12`）写入 `.jsonl`，回放时自动重新分发 `telemetry_vision`，无需改动录包格式。

#### 4.3 修改 `tools/dart_studio/bridge_agent.py`（小电脑 `/dev/ttyACM0` 帧级复接）

- 保持现有参数完全向后兼容，新增可选参数 `--vision-pty`（默认空，不启用 PTY 时与旧行为一致；小电脑上车时传如 `--vision-pty /tmp/ttyDartVision`）。
- 拆出纯逻辑帧切分辅助函数（如 `extract_complete_frames(parser, chunk)`），在 Linux/POSIX 上启用 `--vision-pty` 时：
  1. 独占打开物理串口（如 `/dev/ttyACM0`）；
  2. `pty.openpty()` 创建伪终端并设置 raw 模式（`termios` 关闭回显/换行转换），在 `--vision-pty` 路径建立符号链接并设权限 `0666`，退出时清理链接；
  3. `vision_rx_loop` 从 PTY master 读取视觉进程发出的字节流，经 `HostFrameParser` 提取出**完整的 16 B `0xA5` 帧**后，获取 `serial_write_lock` 原子写入 `/dev/ttyACM0`；
  4. `ws_tx_loop` 从 WebSocket 收到 DartStudio 字节流后，同样经 `HostFrameParser` 按完整 `0xAA 0x55` 帧（或单条 WS 二进制消息本身即完整帧）获取同一把 `serial_write_lock` 原子写入 `/dev/ttyACM0`；
  5. `serial_rx_loop` 读 `/dev/ttyACM0` 后透明广播给所有已连 WebSocket 客户端，**不向视觉 PTY 回灌 Studio 二进制遥测**（避免塞满视觉读缓冲）。
- 这样小电脑上同时运行 `bridge_agent.py --port /dev/ttyACM0 --vision-pty /tmp/ttyDartVision` + 视觉节点（串口指向 `/tmp/ttyDartVision`）+ DartStudio（连接 `ws://127.0.0.1:8766` 或局域网桥接），实现**零字节交错**的并发接入。

#### 4.4 修改 `tools/dart_studio/web/index.html`

- 顶栏 `.status-strip` 新增胶囊 `<span class="pill" id="bVision">VIS <strong>离线</strong></span>`：
  - `online=false`：灰显 `VIS 离线`；
  - `online=true && !has_target`：常规 `VIS 无目标`；
  - `online=true && has_target`：绿显 `VIS 锁定 +2.50°`（若 `dir_sign_mismatch` 标黄并附加 `!符号` 提示）。
- 右侧「实时遥测」标签页（`#tabTelem`）新增「视觉输入 (0xA5)」卡片，展示：
  - 在线 / 目标状态（`在线·锁定` / `在线·无目标` / `离线`）
  - `Yaw` 增量（`+0.0436 rad (+2.50°)`）
  - 方向 / 距离模式（`左侧 / 无偏差`，符号矛盾时醒目提示）
  - 视觉时间戳 `vision_ts_ms` / 处理耗时 `t_offset_ms` / C 板帧龄 `age_ms`
  - 帧统计：`ok` / `invalid` / `crc_err`
- 示波器新增第 3 组预设按钮「视觉 / Yaw」（`SCOPE_PRESETS.vision`）：缓存最新 `telemetry_vision` 字段并在 `onTelemetryFast` 推入示波器样本（`vis_yaw_deg`、`vis_t_offset_ms`、`vis_age_ms` 与 `yaw_pos`），无需改 `scope.js` 即可直接实时看视觉抖动、延迟与帧龄曲线。
- 连接断开时复位 `bVision` 与视觉卡片缓存。

#### 4.5 修改 `tools/dart_studio/test_protocol.py` 与 `tools/dart_studio/test_sessions.py`

- `test_protocol.py` 新增：
  - `test_vision_frame_vectors`：验证修订后示例 1（`9A 8A`）与示例 2（`58 87`）的编码/解码往返，以及坏 CRC / 非法 `state` / `NaN` 拒绝；
  - `test_telemetry_vision_decode`：验证 26 B 完整字段、位标志属性及短包异常。
- `test_sessions.py` 新增：
  - `test_dispatch_telemetry_vision`：验证 `StudioEngine._dispatch_studio` 收到 `0x12` 后广播完整 `telemetry_vision` 字段；
  - `test_bridge_frame_demux_atomic`：验证 `bridge_agent` 复接帧切分函数在视觉 `0xA5` 半包与 Studio `0xAA 0x55` 并发输入下不交错破坏帧边界。

---

### 阶段 5：台架模拟工具

- **新增文件**：`C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher\tools\fake_vision.py`（参照 `tools/fake_referee.py` 风格，仅用 Python 标准库，可选 `pyserial` + Windows `Win32Port` 兜底，兼容 Linux 与 Windows）。
- **核心功能**：
  - `--selftest`：不接硬件自检（验证修订版示例 1/2 精确字节与 CRC16-Modbus、坏 1 bit 必拒、逐字节滑窗解析抗噪声/半包/粘包）；
  - `--dry-run`：仅打印 16 B 十六进制帧与字段摘要；
  - `--port <串口或PTY>`、`--fps 30`、`--send-mode always|detected`、`--wave fixed|sweep|toggle`、`--yaw-deg 2.5`、`--t-offset 20`、`--inject-noise`（周期混入随机噪声/错 CRC 帧测试滑窗自同步）；
  - 运行期键盘交互（`s` 切有/无目标、`[`/`]` 步进调整 yaw、`p` 暂停发包测试 200 ms 离线判定、`e` 注入一帧坏 CRC、`n` 注入噪声字节、`q` 退出）。

---

## 3. 验收标准与验证命令

> 注意：当前最新工作副本位于 `dart-fw/Modules/local/DartLauncher`，实施期间**不要执行 `xrobot setup --update`**；Windows 下 Ninja 并发偶发归档截断，固件构建必须使用 **`-j 1`**，且因 `sizeof(HostPort)` / `sizeof(DartLauncher)` 改变，必须确认 **`app_main.cpp.obj` 同步重编**。

### 3.1 离线自动化验证命令（全部需 PASS）

1. **固件主机单测 + HX711 回归 + 纯逻辑依赖检查**：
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
   - **验收标准**：`host_test.exe`（含 `TestFiveK()` 全部断言）与 `hx711_port_test.exe` 零警告零失败；纯逻辑依赖检查**零输出**。

2. **固件 ARM 交叉构建与 `app_main.cpp.obj` 重编核查**：
   ```powershell
   Set-Location C:\Users\Lenovo\Desktop\xrobot\dart-fw
   cmake --build --preset debug -j 1
   if ($?) { Get-FileHash build\debug\DevC.elf -Algorithm SHA256 }
   ```
   - **验收标准**：零错误、模块新增代码零新警告；构建日志中明确出现 `app_main.cpp.obj`、`host_protocol.cpp.obj`、`vision_frame.cpp.obj`、`host_port.cpp.obj`、`launcher_hw.cpp.obj` 重编；记录新 `DevC.elf` SHA-256 及 RAM/FLASH 占用。

3. **DartStudio Python 单测与前端 JS 语法检查**：
   ```powershell
   Set-Location C:\Users\Lenovo\Desktop\xrobot
   .\.venv\Scripts\python.exe -m unittest discover -s tools\dart_studio -p "test_*.py" -v
   node --check tools\dart_studio\web\scope.js
   .\.venv\Scripts\python.exe -c "import re, pathlib, subprocess, tempfile; html = pathlib.Path('tools/dart_studio/web/index.html').read_text(encoding='utf-8'); js = re.findall(r'<script>([\s\S]*?)</script>', html)[-1]; p = pathlib.Path(tempfile.gettempdir()) / 'dart_studio_inline_check.js'; p.write_text(js, encoding='utf-8'); subprocess.run(['node', '--check', str(p)], check=True)"
   ```
   - **验收标准**：全部 `test_*.py` 用例 PASS（含新增 5k 视觉协议、引擎分发与复接切分单测）；`scope.js` 与 `index.html` 内联脚本 `node --check` 零语法错。

4. **台架仿真工具自检**：
   ```powershell
   Set-Location C:\Users\Lenovo\Desktop\xrobot
   .\.venv\Scripts\python.exe dart-fw\Modules\local\DartLauncher\tools\fake_vision.py --selftest
   .\.venv\Scripts\python.exe dart-fw\Modules\local\DartLauncher\tools\fake_vision.py --dry-run --wave fixed --yaw-deg 2.5 --count 2
   ```
   - **验收标准**：`--selftest` 退出码 0；`--dry-run` 输出与修订版示例 1 规则一致的 16 B 十六进制帧。

### 3.2 台架 / 上车实测验收项（待用户烧录后执行）

1. **台架单口复接闭环**：在小电脑启动 `bridge_agent.py --port /dev/ttyACM0 --vision-pty /tmp/ttyDartVision`，同时连接 DartStudio 并运行 `fake_vision.py --port /tmp/ttyDartVision --wave sweep`：
   - DartStudio 顶栏 `VIS` 胶囊实时更新角度，「实时遥测」与「视觉 / Yaw」示波器曲线连续无卡顿，原有 50 Hz `TelemetryFast` 与在线调参不受干扰；
   - 按 `p` 暂停发包后约 200 ms 切为 `VIS 离线`；注入坏 CRC / 噪声后 `rx_crc_errors` 递增但后续合法帧秒级自同步恢复；
   - 整个过程无任何电机运动、无蜂鸣器报警、无 `SafetyFault`。
2. **对接真实视觉程序**：将视觉 `config/system_config.yaml` 的 `device_name` 指向 `/tmp/ttyDartVision`、`send_mode` 切为 `always`，在 DartStudio 核对真实 `yaw / direction / t_offset / rx_ok / rx_crc_errors`，确认 `dir_sign_mismatch` 为 `0` 且实测数值与视觉 `[TX]` 日志完全一致。

---

## 4. 风险点与需人工确认处

| 编号 | 风险点 / 待确认项 | 影响说明 | 建议默认值 / 处置策略 |
|---:|---|---|---|
| **R1** | **Linux 小电脑 `/dev/ttyACM0` 单口共用方式**（需确认） | 视觉节点与 DartStudio 不能同时直接 `open(/dev/ttyACM0)`；标准 C 板仅有一个物理 USB 口（`usb_otg_fs`） | 默认按阶段 4.3 由 `bridge_agent.py --vision-pty /tmp/ttyDartVision` 统一独占物理口并帧级互斥复接；若视觉组更希望直接把帧发给本地 UDP/Socket 而非 PTY，可在实施前改用 UDP 入口（工作量等价） |
| **R2** | **视觉端 `send_mode` 是否可切为 `always`**（需视觉组确认） | `detected` 模式下无目标不发包，电控无法区分“无目标”与“进程崩溃/线松” | 修订文档明确推荐比赛与调试统一用 `always`（无目标发 `state=0`），电控超时取 `200 ms`；若视觉组坚持 `detected`，则 5k 只显示 `online` 为“近期有目标帧”，不用于链路掉线告警 |
| **R3** | **视觉实际程序发出的字节序核对**（需视觉组提供 2~3 帧真实 hex + 日志） | v1.0 示例 1 同时出现 `yaw` 值错误、`t_offset` 误写大端、`timestamp_ms` 换算错；必须核实是“仅文档笔误”还是“发送代码里 `t_offset` 也写反了字节序” | 固件与工具按规范全小端实现；上车联调第一步先在 DartStudio 对照视觉 `[TX]` 日志和 `t_offset_ms`，若发现 `t_offset` 显示几万 ms 即可立刻定位是视觉代码大端 bug |
| **R4** | **帧格式可扩展性与下行帧是否升级 v2.0**（需确认） | v1.0 单字节 `0xA5` 帧头在孤立噪声下可能使紧随的短 Studio 帧延后等待至凑够 16 B；且缺少 `seq` 与电控→视觉下行帧（如当前 yaw 角） | **5k 阶段不改 16 B 上行线格式、不加下行帧**，确保最快联调打通；若视觉组后续确实需要当前 yaw 或闭环触发标志，再单独立项升级 v2.0（或将视觉帧并入 `0xAA 0x55` 统一帧，彻底消除单字节 `0xA5` 误匹配） |
| **R5** | **yaw 坐标系、相机安装位与机械标定**（留待后续任务，需提前与视觉组对齐） | 视觉 `yaw` 为增量角（左/逆时针为正），但相机装在底座还是随 yaw 转动部分、光轴零位如何标定、与固件 M2006 输出轴 rad（`span=43.375 rev`）的换算及正负号尚未实测 | 5k 只原样展示视觉 `yaw`（rad/deg）并提示 `dir_sign_mismatch`，**不驱动 yaw 轴**；把正负号与比例标定作为后续瞄准任务的前置实测项 |
| **R6** | **`sizeof(DartLauncher)` 变化引发的增量构建踩坑风险** | 5c 曾因 `app_main.cpp.obj` 未重编导致 `.bss` 越界 `HardFault` | 强制 `-j 1` 构建并在验收日志核对 `app_main.cpp.obj` 重编；`HostPort` 线程栈维持 2048 B，禁止在栈上新增大数组 |
| **R7** | **规则 S22 无线禁用与现场看状态方式** | 比赛规则禁止车上带 Wi-Fi/蓝牙；正式比赛不能靠无线桥接给外部电脑看 DartStudio | 小电脑本机可直接运行 `DartStudio` + `bridge_agent`（无无线依赖）；平时实验室调参可用有线网口桥接或在赛前拆/禁无线 |

---

## 5. 后续任务路线（明确不在 5k 内）

1. **后续任务 5l（或实车标定专项）：视觉真帧验证与 yaw 标定**
   - 采集视觉节点实际输出的原始 16 进制帧与日志，确认无字节序差异；
   - 确认相机安装刚体（底座 vs 随动炮筒）、光轴与发射方向对零方法、实测 16 m 与 25 m 静态 yaw 抖动标准差及 `t_offset` 分布；
   - 实车标定 `YawGeometry`（输出轴 rad ↔ 炮筒偏航角 rad 映射与正负号），补齐预置位中间留余量策略。
2. **后续任务（视觉闭环瞄准与随机固定目标集成，对应 `rules-2027-dart.md` 五.12 步骤 5）**
   - 实现“yaw 停稳 → 等待 `t_offset` + 传输余量（约 100~150 ms）→ 连续多帧均值/中值滤波 → 限幅计算目标 yaw → 转动并复核进容差”闭环状态机；
   - 与预置位（Flash 存储）及 3c 比赛流程联调（仅随机固定目标 `tgt=2` 启用视觉修正，并由用户敲定视觉离线/无目标时的降级策略：等待、按预置位发射或放弃）。
3. **后续任务（按需）：视觉协议 v2.0 与电控→视觉下行帧**
   - 与视觉组会签是否升级双字节帧头/`len`/`cmd_id`/`seq` 及电控回传帧（当前 yaw 角度、停稳标志、比赛阶段、选定目标）。
4. **独立并行任务（不与 5k 耦合）**
   - 5j 烧录实车验收；5e 皮筋稳定性/衰老监测实施；DartStudio 3D 孪生 `twin.py` yaw 方向修正。

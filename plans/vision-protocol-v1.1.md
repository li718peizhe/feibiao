# 破阵天矛系统 - 电控通信协议（视觉 → 电控上行）

- **版本**：v1.1（2026-12-15 修订）
- **协议名称**：RM Missile Protocol
- **适用系统**：RoboMaster 2027 迫击炮/飞镖视觉系统 ↔ 电控 C 板
- **上游原件**：`plans/vision-protocol-v1.0-20261031.md` 与 `C:\Users\Lenovo\Downloads\电控通信协议.md` 保持不动；本文件是 v1.1 修订稿，**16 B 上行线格式不变**。
- **对应固件**：`dart-fw/Modules/local/DartLauncher/src/vision_frame.{hpp,cpp}`（纯逻辑解码/跟踪）、`src/host_protocol.{hpp,cpp}`（单口滑窗解复用 + `TelemetryVision 0x12` 诊断上报）、`tools/dart_studio/`（上位机显示）、`tools/fake_vision.py`（台架假视觉）。
- **本轮不改**：不改 16 B 上行帧字节布局；不实现电控 → 视觉下行帧（仅附录 v2.0 草案）；不改 BSP / USART1 视觉口 / 设备波特率（视觉走 C 板 USB CDC，115200 8N1 为视觉端默认串口参数）。

---

## 1. v1.1 修订摘要与勘误

v1.0 原文存在的 4 类问题及本版处理：

| 编号 | v1.0 问题 | v1.1 处理 |
|---:|---|---|
| E1 | 示例 1/2 十六进制多处有误，且 CRC 写成 `XX XX` / `待计算` | 用 `struct` + CRC16-Modbus 复算并给出完整 16 B 帧与 CRC（见第 3 节） |
| E2 | 推荐 `detected` 模式（无目标不发包），又与“>100 ms 无数据视为异常”矛盾 | 推荐 **`send_mode: "always"`** 作为心跳；电控离线阈值改为 **`age_ms > 200 ms`**（C 板本地时钟）；`detected` 模式的“无帧”不能当掉线 |
| E3 | 示例接收代码 `read(16)` 无帧同步，丢 1 字节永久错位 | 改为**逐字节滑窗找 `0xA5` + 满 16 B 验 CRC16-Modbus + 失败丢首字节重同步**的状态机，并补字段边界校验 |
| E4 | 单字节 `0xA5` 帧头无 len/cmd_id/seq；`yaw` 是增量角，电控尚未回传当前 yaw；未说明 C 板 USB CDC 单口共用 | 补“单口共存说明”（C 板 USB CDC 同时承载 `0xAA 0x55` 与 `0xA5`；小电脑 `bridge_agent.py --vision-pty` 帧级复接）；`yaw` 增量语义与 `direction` 辅助核对写清；v2.0 演进草案列附录（待会签，不在本轮实现） |

### 1.1 勘误表（v1.0 错值 → v1.1 正确值）

| 位置 | v1.0 原文 | 正确值 / 说明 |
|---|---|---|
| 示例 1 `yaw` | `6D E0 07 3F`，注 `0.04363 rad ≈ 2.5°` | `6D E0 07 3F` 实为 **0.5308 rad（≈30.4°）**；精确 2.5° 的 `float32` 为 `0.04363323f` → 小端 **`C2 B8 32 3D`**（若按字面 `0.04363f` 则 **`5F B5 32 3D`**），两种字节均给 CRC |
| 示例 1 `t_offset` | 十六进制 `00 64`，注 `100 ms` | `00 64` 按小端是 `0x6400` = **25600 ms**；100 ms 应为 **`64 00`** |
| 示例 1/2 `timestamp_ms` | 字节 `00 12 34 56`，注 `0x56341200 = 1446048256 ms` | `0x56341200` = **1446253056 ms**（十进制算错） |
| 示例 1/2 `checksum` | `XX XX` / `待计算` | 示例 1 精确版 CRC=0x8A9A → **`9A 8A`**；示例 1 字面版 CRC=0x748F → **`8F 74`**；示例 2 CRC=0x8758 → **`58 87`** |
| 第 177 行示例 2 注释 | 字节 `A5 00 00 00 00 00 00 00 00 12 34 56 00 00` 只有 14 字节 | 补 CRC 两字节成 16 B：`... 58 87` |

---

## 2. 串口与帧格式

### 2.1 串口配置（视觉端默认值，本轮不改）

| 参数 | 默认值 | 说明 |
|---|---|---|
| 设备名 | `/dev/ttyACM0`（视觉端默认） | C 板 USB CDC；比赛时由小电脑本机 DartStudio / `bridge_agent.py` 共用，见第 6 节 |
| 波特率 | `115200` | USB CDC 实际为虚拟串口，参数保持一致即可 |
| 数据位 / 停止位 / 校验 / 流控 | `8` / `1` / `None` / `None` | 固定 |

### 2.2 数据包结构（视觉 → 电控，总长固定 16 字节，全部小端）

| 字节偏移 | 字段名 | 类型 | 长度 | 说明 |
|---:|---|---|---:|---|
| 0 | `header` | `uint8_t` | 1 | 帧头，固定 `0xA5` |
| 1 | `state` | `uint8_t` | 1 | 目标状态：`0` 无目标，`1` 有目标（仅这两个值合法） |
| 2–5 | `yaw` | `float32` | 4 | yaw 轴**增量**角度（rad，IEEE 754 小端），范围 `[-π, π]` |
| 6 | `direction` | `uint8_t` | 1 | 目标方位：`0` 正对（±2° 内），`1` 左侧，`2` 右侧 |
| 7 | `distance_mode` | `uint8_t` | 1 | 距离偏差：`0` 无偏差（默认），`1` 近，`2` 远 |
| 8–11 | `timestamp_ms` | `uint32_t` | 4 | 视觉系统图像捕获时间戳（ms，视觉本地时钟） |
| 12–13 | `t_offset` | `uint16_t` | 2 | 图像处理耗时 / 时间补偿（ms） |
| 14–15 | `checksum` | `uint16_t` | 2 | CRC16-Modbus（对前 14 字节计算，结果小端存放） |

### 2.3 字段语义与合法性边界

- **`state`**：合法值只有 `0` / `1`。其他值整帧作废。
- **`yaw`**：炮筒需要转的**增量角**（不是当前绝对航向角）。
  - `yaw > 0`：目标在左侧，需要逆时针（向左）转；`yaw < 0`：目标在右侧，需要顺时针（向右）转；`yaw = 0`：已对准。
  - 电控本轮**不闭环使用** `yaw`，只显示与统计；`|yaw| > π + 1e-4` 或 `NaN/Inf` 整帧作废。
  - 增量语义意味着视觉端每帧独立给出“当前应转多少”，不累加；电控当前 yaw 位置回传属于 v2.0 草案。
- **`direction`**：合法值 `0/1/2`。**仅用于辅助核对 `yaw` 正负号**：`yaw > +2°` 却报 `direction=2（右侧）`，或 `yaw < -2°` 却报 `direction=1（左侧）`，电控记为 `dir_sign_mismatch` 诊断位并显示 `!符号`，**不触发故障、不改变控制**。
- **`distance_mode`**：合法值 `0/1/2`。当前固定 16 m 场景，视觉端固定发 `0`。
- **`timestamp_ms`**：视觉端图像捕获时的本地毫秒时钟（32 位回绕由差值处理）；电控只做显示与 `TelemetryVision` 透传，不做跨设备时钟对齐。
- **`t_offset`**：图像处理/预测补偿耗时 ms；若视觉端误写成大端，DartStudio 的 `t_offset` 会显示成几万 ms，可据此定位。
- **`checksum`**：CRC16-Modbus（多项式 `0xA001`，初值 `0xFFFF`，低字节先发）；计算范围是前 14 字节（不含 CRC 本身）。

**整帧字段校验清单**（电控与 DartStudio 一致）：

1. `raw[0] == 0xA5`；
2. `CRC16-Modbus(raw[0:14]) == raw[14] | (raw[15] << 8)`；
3. `state ∈ {0, 1}`；
4. `direction ∈ {0, 1, 2}`；
5. `distance_mode ∈ {0, 1, 2}`；
6. `isfinite(yaw)` 且 `|yaw| <= π + 1e-4`。

任一条不满足：整帧拒收、不改写已保存的最近有效帧、不刷新在线计时，只累加字段非法计数（`rx_invalid`）；CRC/帧同步失败累加到 `rx_crc_errors`。

---

## 3. 数据示例（v1.1 修订版，均已用 `struct` + CRC 复算）

### 示例 1：检测到目标（向左 2.5°，精确 `yaw = 2.5° = 0.04363323f`）

```text
十六进制数据（16 字节）：
A5 01 C2 B8 32 3D 01 00 00 12 34 56 64 00 9A 8A
```

| 字段 | 字节 | 解析值 |
|---|---|---|
| `header` | `A5` | `0xA5` |
| `state` | `01` | `1`（有目标） |
| `yaw` | `C2 B8 32 3D` | `0.04363323 rad ≈ 2.50°`（`struct.pack('<f', 0.04363323)`） |
| `direction` | `01` | `1`（左侧） |
| `distance_mode` | `00` | `0`（无偏差） |
| `timestamp_ms` | `00 12 34 56` | `0x56341200` = `1446253056 ms` |
| `t_offset` | `64 00` | `100 ms` |
| `checksum` | `9A 8A` | CRC16-Modbus = `0x8A9A`（小端 `9A 8A`） |

若视觉端按 v1.0 字面写 `0.04363f`（`struct.pack('<f', 0.04363)` = `5F B5 32 3D`），则完整帧为：

```text
A5 01 5F B5 32 3D 01 00 00 12 34 56 64 00 8F 74
```

CRC = `0x748F`（小端 `8F 74`）。两版 yaw 仅相差约 `3.2e-6 rad`（`0.00018°`），电控均接受；**推荐视觉端直接用 `math.radians(2.5)` 的 `float32`（`C2 B8 32 3D`）**。

### 示例 2：无目标（`always` 模式心跳帧）

```text
十六进制数据（16 字节）：
A5 00 00 00 00 00 00 00 00 12 34 56 00 00 58 87
```

| 字段 | 字节 | 解析值 |
|---|---|---|
| `header` | `A5` | `0xA5` |
| `state` | `00` | `0`（无目标） |
| `yaw` | `00 00 00 00` | `0.0 rad` |
| `direction` | `00` | `0`（正对） |
| `distance_mode` | `00` | `0`（无偏差） |
| `timestamp_ms` | `00 12 34 56` | `1446253056 ms` |
| `t_offset` | `00 00` | `0 ms` |
| `checksum` | `58 87` | CRC16-Modbus = `0x8758`（小端 `58 87`） |

### 3.1 复算校验片段（Python，可独立运行）

```python
import struct

def crc16_modbus(data: bytes) -> int:
    crc = 0xFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc & 0xFFFF

def frame(state, yaw, direction, distance_mode, timestamp_ms, t_offset):
    body = b"\xA5" + struct.pack("<BfBBLH", state, yaw, direction, distance_mode,
                                 timestamp_ms, t_offset)
    assert len(body) == 14
    return body + struct.pack("<H", crc16_modbus(body))

assert frame(1, 0.04363323, 1, 0, 0x56341200, 100) == bytes.fromhex(
    "A5 01 C2 B8 32 3D 01 00 00 12 34 56 64 00 9A 8A")
assert frame(1, 0.04363, 1, 0, 0x56341200, 100) == bytes.fromhex(
    "A5 01 5F B5 32 3D 01 00 00 12 34 56 64 00 8F 74")
assert frame(0, 0.0, 0, 0, 0x56341200, 0) == bytes.fromhex(
    "A5 00 00 00 00 00 00 00 00 12 34 56 00 00 58 87")
```

---

## 4. 发送模式、帧率与离线判定

| 项 | 修订后约定 |
|---|---|
| 帧率 | 视觉端 30~31 FPS（检测延迟 < 33 ms） |
| **推荐发送模式** | **`send_mode: "always"`**：无目标时照常按帧率发 `state=0`、`yaw=0.0f`、`timestamp_ms` 正常更新的帧作为**心跳** |
| 电控离线判定 | 按 **C 板本地时钟**：最近一次**合法**帧距今 `age_ms > 200 ms` 判离线（替代 v1.0 的 100 ms；30 FPS 下约丢 6 帧才离线，容忍偶发调度抖动） |
| 电控在线定义 | 开机以来至少收到过 1 帧合法帧且 `age_ms <= 200 ms`；在线且有目标 = 在线 且 `state == 1` |
| `detected` 模式 | 无目标时不发包。此时**无帧不能当掉线依据**（只表示“近期没有目标帧”），电控只显示“近期有目标帧”，不可用于掉线判断。仍兼容，但不推荐 |
| 非法帧 | CRC 错 / 帧头错 / 字段越界：不续命（不刷新 `age_ms`）、不改写最近有效帧，只计数 |
| 串口重连 | 视觉端断开后每秒重连一次；重连上后从当前帧继续，无需握手 |

说明：v1.0 写“建议实现超时检测（>100 ms 无数据视为异常）”与 `detected` 推荐互相矛盾；v1.1 统一为 `always` + 200 ms。电控收到离线/无目标/坏帧/符号矛盾时**只更新诊断显示，绝不触发 `SafetyFault`、不阻塞任何手动/半自动/连发/比赛流程、不驱动 yaw 或执行器**。

---

## 5. 接收参考实现（逐字节滑窗状态机）

### 5.1 算法

1. 维护一个字节缓冲（FIFO）。
2. 取 `buf[0]`：
   - 不是 `0xA5`：丢首字节，继续；
   - 是 `0xA5` 且 `len(buf) >= 2` 且 `buf[1] > 1`：`state` 合法值只有 `0/1`，说明这是**孤立的 `0xA5` 噪声**，立刻丢首字节重同步（避免紧随的短帧一直等待凑满 16 B）；
   - 是 `0xA5` 且不足 16 字节：等待更多字节；
   - 满 16 字节：验 CRC16-Modbus（前 14 字节）与 `buf[14..15]`；失败 → 计 `crc_errors`，丢**首字节**后重试（滑窗，不会永久错位）；成功 → 再做字段边界校验，合法则交给上层并移除 16 字节，非法则计 `rx_invalid` 并同样移除 16 字节。
3. 合法帧：更新最近有效帧、`last_rx_ms = now`、`ever_seen = true`、`rx_ok += 1`。
4. 快照（C 板本地 `now_ms`，无符号 32 位差值处理回绕）：
   - `elapsed = now_ms - last_rx_ms`（`uint32`）；
   - `online = ever_seen && elapsed <= 200`；
   - `age_ms = ever_seen ? min(elapsed, 0xFFFF) : 0xFFFF`；
   - `has_target = online && state == 1`；
   - `dir_sign_mismatch = has_target && ((yaw > +2° && direction == 2) || (yaw < -2° && direction == 1))`。

### 5.2 Python 参考代码（与 `src/vision_frame.cpp` 行为一致）

```python
import math, struct

MAGIC, FRAME, TIMEOUT_MS = 0xA5, 16, 200

def crc16_modbus(data: bytes) -> int:
    crc = 0xFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc & 0xFFFF

def decode(raw: bytes):
    if len(raw) != FRAME or raw[0] != MAGIC:
        return None
    if crc16_modbus(raw[:14]) != struct.unpack_from("<H", raw, 14)[0]:
        return None
    state, yaw, direction, distance_mode, ts, t_offset = struct.unpack_from("<BfBBLH", raw, 1)
    if state > 1 or direction > 2 or distance_mode > 2:
        return None
    if not math.isfinite(yaw) or abs(yaw) > math.pi + 1e-4:
        return None
    return dict(state=state, yaw=yaw, direction=direction, distance_mode=distance_mode,
                timestamp_ms=ts, t_offset=t_offset)

class SlidingReceiver:
    def __init__(self):
        self.buf = bytearray()
        self.latest = None
        self.last_rx_ms = 0
        self.ever_seen = False
        self.rx_ok = 0
        self.rx_invalid = 0
        self.crc_errors = 0

    def feed_byte(self, byte: int, now_ms: int):
        self.buf.append(byte & 0xFF)
        while self.buf:
            if self.buf[0] != MAGIC:
                del self.buf[0]
                continue
            if len(self.buf) >= 2 and self.buf[1] > 1:   # 孤立 0xA5 噪声，提前重同步
                del self.buf[0]
                continue
            if len(self.buf) < FRAME:
                return None
            raw = bytes(self.buf[:FRAME])
            if crc16_modbus(raw[:14]) != struct.unpack_from("<H", raw, 14)[0]:
                self.crc_errors += 1
                del self.buf[0]                          # 丢首字节滑窗重同步
                continue
            del self.buf[:FRAME]
            frame = decode(raw)
            if frame is None:
                self.rx_invalid += 1                     # CRC 对但字段非法
                continue
            self.latest = frame
            self.last_rx_ms = now_ms & 0xFFFFFFFF
            self.ever_seen = True
            self.rx_ok += 1
            return frame
        return None

    def snapshot(self, now_ms: int):
        if not self.ever_seen:
            return dict(online=False, ever_seen=False, has_target=False,
                        dir_sign_mismatch=False, age_ms=0xFFFF)
        elapsed = (now_ms - self.last_rx_ms) & 0xFFFFFFFF
        online = elapsed <= TIMEOUT_MS
        has_target = online and self.latest["state"] == 1
        deadband = math.radians(2.0)
        yaw, direction = self.latest["yaw"], self.latest["direction"]
        mismatch = has_target and ((yaw > deadband and direction == 2) or
                                   (yaw < -deadband and direction == 1))
        return dict(online=online, ever_seen=True, has_target=has_target,
                    dir_sign_mismatch=mismatch, age_ms=min(elapsed, 0xFFFF))
```

> 完整字段与 `dir_sign_mismatch` 见固件 `src/vision_frame.cpp`（`VisionTracker::Snapshot`）；C 板侧 `HostFrameParser`（`src/host_protocol.cpp`）在同一串口里同时跑本状态机与 `0xAA 0x55` Studio 帧解析。

---

## 6. 单口共存说明（C 板 USB CDC 与视觉小电脑）

### 6.1 现状

- C 板 `STDIO::read_/write_` 指向 `usb_otg_fs_cdc`（小电脑上即 `/dev/ttyACM0`）；`usart1` 已给 RS485 拉力变送器，**不改 BSP/USART1/波特率**。
- 同一 USB CDC 口上同时出现两种上行帧：
  - DartStudio 二进制协议：`0xAA 0x55 ver type seq len payload... CRC16-Modbus`；
  - 视觉上行帧：`0xA5 state yaw(4) direction distance_mode timestamp(4) t_offset(2) CRC16-Modbus`。
- 两种帧首字节不同（`0xAA` vs `0xA5`），都自带 CRC16-Modbus；C 板用逐字节滑窗解复用（`HostFrameParser`），视觉帧进入只读 `VisionTracker`，Studio 帧进入调参/遥测处理。**写端必须整帧写入**，不能两帧字节交错。
- 电控发往 DartStudio 的 `TelemetryVision (0x12)` 是独立的 26 B 诊断载荷（见固件 README），不会出现在视觉上行线上，也不要求视觉端解析。

### 6.2 小电脑单口复接拓扑（`bridge_agent.py --vision-pty`，可选、默认关闭）

```text
C 板 USB CDC (/dev/ttyACM0)
        ▲ 整帧原子写（同一写锁）
        │
  bridge_agent.py ──WebSocket──▶ DartStudio（小电脑本机浏览器/服务）
        │  ▲
        │  └─ 物理串口收到的字节透明广播给 WebSocket（不回流给视觉）
        ▼
  PTY 符号链接（--vision-pty /tmp/ttyDartVision，0666）
        ▲
        │ 视觉进程独占打开该 PTY，持续写 16 B 0xA5 帧
  vision 程序（send_mode: always）
```

- 物理串口只能被一个进程独占：由 `bridge_agent.py --port /dev/ttyACM0 --vision-pty /tmp/ttyDartVision` 打开；
- 桥接内部把视觉侧 PTY 字节按 16 B `0xA5` 帧切分、把 DartStudio WebSocket 侧字节按 `0xAA 0x55` 帧切分，两者用**同一把写锁整帧写入**物理串口，保证不交错；
- 不启用 `--vision-pty` 时 `bridge_agent.py` 行为与旧版（透明字节转发）完全一致；
- 若视觉组后续改用本地 UDP/Socket 入口，可用等价复接方式替换，不影响本协议 16 B 帧格式。

---

## 7. 附录：v2.0 演进草案（待视觉组会签，**不在本轮实现**）

> 下列内容仅为讨论稿：本轮固件、DartStudio、`fake_vision.py` 均**不实现** v2.0，16 B 上行线格式在会签前保持不变。

1. **帧头扩展**：双字节帧头（如 `0xA5 0x5A`）+ `ver` + `cmd_id` + `seq` + `len` + 载荷 + CRC16-Modbus，支持可变长度与多消息类型，降低孤立 `0xA5` 误同步概率。
2. **电控 → 视觉下行反馈帧**（同串口双向）：
   - 当前炮筒 yaw 绝对角/增量参考（供视觉端判断是否已对准、做预测补偿）；
   - 电控状态（在线/离线、比赛阶段、是否允许闭环、当前控制目标）；
   - 帧确认（`ack_seq`）与时间同步（C 板 `board_ms`）；
   - 触发方式：视觉端发送心跳后电控周期回传，或电控主动周期上报。
3. **新增上行字段**：目标 ID/置信度、像素坐标、预测提前量、视觉端状态码（正常/丢目标/遮挡/标定异常）、`yaw` 绝对角与增量角并存（显式版本字段区分）。
4. **升级流程**：视觉组与电控组会签后另立任务；双端先同时兼容 v1.1 与 v2.0，再按 `ver` 字段切换；v1.1 的解析器按首字节 `0xA5` 与当前 16 B 规则继续保留作为降级路径。

---

## 8. 测试工具

- 台架假视觉：`dart-fw/Modules/local/DartLauncher/tools/fake_vision.py`
  - `--selftest`：校验两示例字节/CRC、任意 1 bit 损坏拒收、字段边界、滑窗抗噪声/半包/粘包；
  - `--dry-run --wave fixed --yaw-deg 2.5 --count 2`：打印的帧与本文示例 1 一致（默认 `--t-offset 100` 对齐示例 1，串口默认 20）；
  - `--port <串口或 PTY>`、`--fps 30`、`--send-mode always|detected`、`--wave fixed|sweep|toggle`、`--inject-noise`；运行期按键见 `--help`。
- DartStudio：`tools/dart_studio/` 解码 `TelemetryVision 0x12`，顶栏 `VIS` 胶囊 + 「实时遥测」页「视觉输入 (0xA5)」卡片 + 示波器「视觉 / Yaw」预设。

---

**文档结束**

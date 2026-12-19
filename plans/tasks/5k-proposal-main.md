# 任务 5k A 版方案（主对话）：视觉协议修订 + 电控侧视觉帧接入 + DartStudio 视觉状态显示

- **日期**：2026-12-15
- **任务号**：5k
- **对应事项**：Orca item（新建）
- **作者**：主对话（A 版）
- **目标工作副本**：`C:\Users\Lenovo\Desktop\xrobot\dart-fw\Modules\local\DartLauncher`（分支 `snapshot/local-working-copy`，保留现有 5d/标定/5f/5g/5h/5i/5j 未提交改动，**严禁运行 `xrobot setup` / `xrobot setup --update`**）；上位机 `C:\Users\Lenovo\Desktop\xrobot\tools\dart_studio`；协议文档 `C:\Users\Lenovo\Desktop\xrobot\plans\`（上游原文副本在 `C:\Users\Lenovo\Downloads\电控通信协议.md`）

---

## 一、背景与需求

1. 视觉和 Linux 小电脑已经上车；用户自己的电脑不能再接 C 板 USB 串口，以后查看飞镖状态只能靠小电脑上的 DartStudio 上位机程序。
2. 视觉组协议 v1.0（`plans/vision-protocol-v1.0-20261031.md`，与 Downloads 里 `电控通信协议.md` 同文）有 4 类错误/设计矛盾：
   - **示例 1 十六进制多处有误**：
     - `yaw` 的 `6D E0 07 3F` 按小端 float 是 0.5308 rad (30.4°)，不是文档写的 0.04363 rad (2.5°)；按文档声称值 0.04363 rad 的小端字节应为 `5F B5 32 3D`（若按精确 2.5° = 0.043633 rad 则是 `C2 B8 32 3D`）。
     - `t_offset` 写 `00 64` 却标 100 ms；小端 100 应为 `64 00`（`00 64` 是 25600）。
     - `timestamp_ms` 的 `00 12 34 56` 小端是 0x56341200 = 1446253056，文档写成 1446048256。
     - 两个示例都没有算出 CRC。
   - **发送模式与超时检测自相矛盾**：推荐 `detected` 模式（仅检测到目标才发包），注意事项又建议电控做 >100 ms 无数据超时报错；无目标时 detected 本就不发包，会误报断联。建议视觉改 `always` 模式持续发心跳（无目标时 `state=0`），或协议区分链路心跳与目标状态。
   - **示例接收代码无帧同步**：文档示例直接 `read(16)`、帧头不对就 return，丢 1 字节就永久错位；电控侧必须做逐字节滑窗找 `0xA5` + CRC 校验的状态机。
   - **帧头与可扩展性**：视觉帧只有单字节 `0xA5`，没有 len / cmd_id / seq；`yaw` 是增量角，目前电控还没有回传当前 yaw 角。
3. 固件已有部分基础：`host_protocol.{hpp,cpp}` 的 `HostFrameParser` 已能在 USB CDC 单口上做 `0xAA 0x55` Studio 帧与 `0xA5` 16 B 视觉帧的滑窗解复用并校验 CRC16-Modbus；但 `HostPort::ThreadMain` 收到 `Result::Vision` 后直接丢弃（不处理）；DartStudio `protocol.py` 的 `HostFrameParser` 也能识别 vision 帧，但 `server.py` 轮询里 `if kind != "studio": continue` 把 vision 帧丢掉；遥测里没有任何视觉状态。
4. 相关约束：C 板 USB CDC（STDIO = `usb_otg_fs_cdc`）同时承载 DartStudio 的 `0xAA 0x55` 帧与调试文本、以及视觉的 `0xA5` 帧（`HostFrameParser` 单口滑窗解复用）；小电脑上视觉程序与 DartStudio 共用 `/dev/ttyACM0` 的假设需现场确认（见风险）。`rules-2027-dart.md` 第五节第 12 条已有接入步骤分析；yaw 已装（M2006，CAN2）、双端回零已做，但视觉 yaw 方向/比例与固件 yaw 的对应关系还没上车标定。

---

## 二、A 版改动设计

### 1. 协议文档修订到 v1.1（以视觉组 v1.0 16 字节帧为基础，不改帧格式）

- **改动文件**：新增 `plans/vision-protocol-v1.1-20261215.md`（从 `plans/vision-protocol-v1.0-20261031.md` 修订而来；保留 v1.0 原文件不删，便于对照；文件内写清相对 v1.0 的勘误表，可直接发视觉组）。
- **具体修订**：
  1. 修正示例 1 全部十六进制与解析：`yaw` 改为 `5F B5 32 3D`（=0.043630 rad ≈ 2.500°，并注明精确 2.5° 为 `C2 B8 32 3D`）；`t_offset` 改为 `64 00`（100 ms）；`timestamp_ms` 解析改为 1446253056；补齐 CRC16-Modbus 小端校验字节（需用程序算出并写入：目标帧 `A5 01 5F B5 32 3D 01 00 00 12 34 56 64 00` 的 CRC=0x748F → `8F 74`；无目标帧 `A5 00 00 00 00 00 00 00 00 12 34 56 00 00` 的 CRC=0x8758 → `58 87`）。
  2. 发送模式：明确**比赛与联调都用 `always` 模式**（30~31 Hz，无目标发 `state=0` 帧作为链路心跳）；在注意事项里把“>100 ms 无数据视为异常”改为“仅对 `always` 模式（或接收端已收到首帧后的持续检测）有效；接收端以约 200 ms 无有效帧判视觉离线”。
  3. 接收端要求：把示例接收代码替换/补充为**逐字节滑窗状态机**（逐个字节找 `0xA5`，凑 16 B 验 CRC16-Modbus，失败丢首字节重找；说明 `0xA5` 可能出现在 float/timestamp 里，靠 CRC 区分），明确禁止直接 `read(16)` 的写法。
  4. 可扩展性/下行：在文档末尾加“已知限制与后续建议”——当前帧无 len/cmd_id/seq，暂保持 v1.0 16 B 兼容不改；若后续改版（v2）再考虑加 len/cmd_id/seq；电控→视觉回传（当前 yaw、比赛阶段、选中目标等）作为待视觉组确认的后续项写入，不在本轮实现。
  5. 补充说明：电控只看 `state` 与 `yaw`（`direction` 仅做正负号核对参考、`distance_mode` 当前恒 0、`timestamp_ms`/`t_offset` 仅记录日志）；当前视觉固定 16 m、25 m 精度需视觉组确认。

### 2. 固件纯逻辑：视觉帧解码与在线状态 `src/vision_frame.{hpp,cpp}`

- **改动文件**：新增 `src/vision_frame.hpp`、`src/vision_frame.cpp`；`test/host_test.cpp` 增加测试。
- **设计**：
  - `struct VisionFrame { bool valid; uint8_t state; float yaw; uint8_t direction; uint8_t distance_mode; uint32_t timestamp_ms; uint16_t t_offset; };`
  - `bool DecodeVisionFrame(const std::array<uint8_t, 16>& bytes, VisionFrame& out)`：按小端解字段（CRC 已由 `HostFrameParser` 校验；可选再做一次 Modbus CRC 校验以自洽，不依赖 HostFrameParser）。
  - `class VisionTracker`：`void Update(const VisionFrame&, double now_sec)` / `void UpdateRaw(...)` / `bool Online(double now) const`（阈值 `kVisionOfflineTime = 0.2`）；保存最近帧（state/yaw/direction/distance_mode/timestamp_ms/t_offset）、`age`、`ok_frames`、`crc_errors`（可由 HostPort 传入）、`last_state`。无目标帧 `state=0` 也刷新在线时间与 age。
  - 常量放到 `dart_params.hpp`（`kVisionOfflineTime = 0.2`）或在 `vision_frame.hpp` 内 `constexpr`，遵循现有代码规范。
  - 纯逻辑不包含 LibXR/HAL/FreeRTOS 头文件。

### 3. 固件适配层：HostPort 处理 Vision 帧并上报 DartStudio

- **改动文件**：`src/hw/host_port.hpp/.cpp`、`src/host_protocol.hpp/.cpp`、`src/hw/launcher_hw.cpp`（`OnMonitor` 可加一行状态打印）、`README.md`。
- **具体改动**：
  1. `HostPort::ThreadMain` 中 `FeedByte` 返回 `Result::Vision` 时调用 `vision_tracker_.UpdateRaw(vision_frame.bytes, now_sec)`，不再丢弃；`crc_errors` 统计从 `parser_.CrcErrors()` 读取（或只统计视觉帧 CRC 失败数）。
  2. 新增 Studio 下行消息类型：在 `HostMsgType` 追加 `VisionStatus = 0x12`（不改 TelemetryFast/Event 已有布局，避免与 5e 计划的 TelemetryEvent 扩展冲突；103 B 的 TelemetryFast 仅剩 9 B 余量放不下视觉字段）。payload 定义 `VisionStatusPayload`（固定小端）：`timestamp_ms(u32)`、`online(u8)`、`state(u8)`、`direction(u8)`、`distance_mode(u8)`、`yaw(float32)`、`age_ms(u16)`、`ok_frames(u16)`、`crc_errors(u16)`、`frame_timestamp_ms(u32)`、`t_offset(u16)`（总 28 B，≤112 B）。
  3. `HostPort::ThreadMain` 在 `session_active_` 时按固定周期（如 10 Hz）发送 `VisionStatus`（类似 TelemetryFast 的限速逻辑），并把最近状态存进快照；无力/无会话时不主动发。
  4. `LauncherHardware::OnMonitor()` 增加一行状态打印（可选）：`Dart vision ok= bad= state= yaw= age=`，遵守 64 B 限制与 20 ms 间隔；不改其他打印。
  5. `README.md` 增加“视觉接入”小节：视觉帧格式、单口共用说明、`VisionStatus` 0x12、状态打印、离线判定 200 ms、`always` 模式要求；同步 DartStudio 视觉面板说明。
  6. `artisans_dart.yaml` 不需要改动（视觉与 DartStudio 共用 `usb_otg_fs_cdc`/STDIO，不走新 UART）；不改 `xrobot_main.hpp`、不跑 `xrobot setup`。

### 4. DartStudio 上位机：接收并显示视觉状态

- **改动文件**：`tools/dart_studio/protocol.py`、`server.py`、`web/index.html`、`web/style.css`（如需）、`test_protocol.py`、`test_sessions.py`。
- **具体改动**：
  1. `protocol.py`：新增 `MsgType.VISION_STATUS = 0x12`、`VisionStatus` dataclass 与 `decode_vision_status(payload)`；补齐 `HostFrameParser` 已有的 vision 帧识别测试（用 v1.1 修正后的两帧作为测试向量，CRC 正确/错误、丢字节重同步）。
  2. `server.py`：`poll_loop` 不再丢弃 `kind == "vision"`：至少统计并转发/展示（方案 A：解析 0xA5 原始帧为 dict 广播 `{"type":"vision_frame",...}`；方案 B：只消费 0x12 `VisionStatus` 帧广播 `{"type":"vision_status",...}`，同时保留对原始 vision 帧计数）。记录到录包/回放可选。
  3. `web/index.html`：右侧或状态区新增“视觉”信息卡/栏位：在线状态（在线/离线/等待帧）、`state`（有目标/无目标）、`yaw`（rad 与 °）、`direction`、`age_ms`、`ok/bad` 计数、帧时间戳与 `t_offset`；离线时置灰。用户以后只能看这个界面，所以必须能一眼看出视觉有没有在发帧、有没有目标、yaw 多少。
  4. 单测：`python -m unittest tools.dart_studio.test_protocol tools.dart_studio.test_sessions tools.dart_studio.test_twin`（用项目 venv）+ `node --check` 内联 JS。

### 5. 台架辅助工具（可选但建议）

- `tools/fake_vision.py`（放在 `dart-fw/Modules/local/DartLauncher/tools/`，与 `fake_referee.py` 同级）：向串口/或 --stdout 发送 30 Hz 修正后的 `0xA5` 帧（可配置 state/yaw/开关），用于台架测试固件/DartStudio 的视觉链路；附 `--selftest` 用两帧真实十六进制校验 CRC/解码。

---

## 三、阶段划分与改动文件清单

| 阶段 | 文件 | 改动内容 |
|---|---|---|
| 阶段 1 文档 | `plans/vision-protocol-v1.1-20261215.md`（新增） | 修正示例 1 十六进制/解析/CRC；always 模式+200 ms 离线；滑窗状态机要求；帧头可扩展性说明与下行待确认项；勘误表 |
| 阶段 2 纯逻辑 | `src/vision_frame.hpp/.cpp`、`src/dart_params.hpp`（如加常量）、`test/host_test.cpp` | `DecodeVisionFrame`、`VisionTracker`（在线/age/计数）；用修正后的两帧做测试向量 + 丢字节重同步测试 |
| 阶段 3 固件适配 | `src/host_protocol.hpp/.cpp`、`src/hw/host_port.hpp/.cpp`、`src/hw/launcher_hw.cpp`、`README.md` | `VisionStatus` 0x12 消息；HostPort 处理 `Result::Vision`、10 Hz 上报；`OnMonitor` 可选 vision 行；README 同步 |
| 阶段 4 上位机 | `tools/dart_studio/protocol.py`、`server.py`、`web/index.html`、`web/style.css`、`test_protocol.py`、`test_sessions.py` | 解码/显示 VisionStatus（及原始 vision 帧计数）；视觉信息卡；单测与 JS 检查 |
| 阶段 5 工具（可选） | `dart-fw/Modules/local/DartLauncher/tools/fake_vision.py` | 假视觉发送器 + `--selftest` |

不改：`xrobot.lock`、`User/RobotConfig/artisans_dart.yaml`、`User/xrobot_main.hpp`、`launch_sequence.*` 安全红线、yaw 控制代码、`twin.py`（暂不改 3D 孪生）。

---

## 四、验收标准

1. **文档**：`plans/vision-protocol-v1.1-20261215.md` 中两个示例的十六进制用 Python `struct` + CRC16-Modbus 复算与文字完全一致；写明 always 模式心跳、>200 ms 离线、逐字节滑窗、可扩展性与下行说明。
2. **主机测试**：`host_test.exe` PASS（新增 `Vision` 解码/在线超时/无目标帧刷新在线/CRC 错帧计数/丢字节重同步用例）；纯逻辑依赖检查零输出。
3. **固件构建**：`cmake --build --preset debug -j 1` 零错零新增警告，确认 `app_main.cpp.obj` 及改动对象重编；记录 RAM/FLASH 与 `DevC.elf` SHA-256。
4. **DartStudio**：`unittest` 全通过（原 14 项 + 新增视觉解码/会话用例），内联 JS `node --check` 通过；带 vision 的录包/假视觉测试下，页面能看到视觉状态、yaw、age 与 ok/bad 计数。
5. **台架**：假视觉 30 Hz 发送修正帧，DartStudio 显示在线/有目标/yaw；停发 >200 ms 显示离线；`state=0` 帧刷新在线但不显示有目标。

---

## 五、风险点与需人工确认处

1. **小电脑上串口共享**：视觉程序与 DartStudio 都要用 `/dev/ttyACM0`（C 板 USB CDC）。需现场确认实际接线/进程方式（是否 vision 只写、DartStudio 读写；或需要 bridge/转发）。本轮固件/DartStudio 按“单口共用、滑窗解复用”已有设计继续；若串口冲突需另加转发进程。
2. **视觉实际帧与 v1.1 文档样本**：本任务只能按用户/文档给的值修正样本（0.04363 → `5F B5 32 3D`）；最好让视觉组给 2~3 帧程序实际发出的原始 hex 做测试向量（rules-2027-dart 第五节第 12 条）。
3. **always 模式需视觉组确认**：协议要求视觉比赛时改 always（无目标发 state=0）；若视觉组坚持 detected，则离线判定需另设心跳帧，本轮先按 always 设计并兼容短时间无帧（200 ms）。
4. **yaw 方向/比例标定与闭环瞄准不在本轮**：`kYawMax=12°`、丝杠 0~12° 只一边，视觉 yaw 为增量 ±π；闭环瞄准需上车标方向符号、行程比例、相机安装方式（跟/不跟 yaw 转）后再另立任务。
5. **下行帧（电控→视觉）与帧头扩展不在本轮**：帧头加 len/cmd_id/seq 需视觉组同步改程序，保持 v1.0 兼容；如用户要求立即改 v2 需先与视觉组确认。
6. **不改安全红线**：视觉数据只作显示/日志，本任务不把视觉接入发射/安全状态机，不修改 `FireBlocker`、`SliderMustHold`、`LockOpenAllowed` 等。

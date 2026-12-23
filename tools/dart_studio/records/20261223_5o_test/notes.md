# 2026-12-23 晚 5o 上板验证与拉力记录

## 5o 自动发射前视觉对中（枪口/炮筒 ± 方向）
- 环境：小电脑 BIAO `exposure=4000/gain=0`、`send_mode=always`；`bridge_agent --vision-pty /tmp/ttyDartVision`；DartStudio 8760/8761；记录 `telemetry.jsonl`（50Hz TelemetryFast + TelemetryEvent，小电脑 `tools/dart_studio/records/20261223_5o_test/`，本机未复制原始大文件）。
- 固件：任务 5o 提交 `731573c`（父 `c9d8eb7`），host_test PASS 1535058 checks、hx711 2193、纯逻辑依赖零输出、debug 构建 RAM 35576 B / FLASH 259396 B，`DevC.elf` SHA-256 `2242eb49d8d1b16038dfbdde79599c560a05e1e73083672cf84f77dfa5c8331e`，`DevC.bin` 259,396 B（SHA-256 `0d9a5173…6deab`），reviewer 第 1 轮 `APPROVED`（`plans/tasks/5o-auto-salvo-vision-aim-review-r1.md`）。用户 2026-12-23 19:50 烧录上板。
- BIAO 标定：`orientation_yaw` 经 16 m 实打迭代：-0.0215（左偏35cm）→ -0.043375（右偏10cm）→ -0.037125（仍右偏10cm，第2轮）→ **-0.030875 rad（-1.769°）**；在线 `ParamId 46 VisionAimTolerance=0.05°`（RAM，板复位回默认 0.15°）；`ParamId 45 VisionYawGain=945`。
- 20:08:29~20:09:50 四发（shot 13~16）：`fault=0`、`homed=31`、每发前视觉 `flags=7`、`has_target=true`、`yaw≈-0.058°~+0.01°`、`dir=0`。**5o 生效证据**：第3发（shot 15）发射前约 0.89 s 在 `Action::Aim` 步（mode=2、latch=1）`yaw_target` 由 116.23 步进到 115.30 rad（Δ≈-0.93 rad≈0.056°）；发射瞬间 `yaw_target=yaw_pos=115.31 rad`、视觉 `yaw=-0.056°`、`dir=0`。用户确认第3/4发（shot 15/16）**正中靶心**。
  - 拉力：pitch=89.60 mm；shot 15 左端观测力 166.9 N（raw 76）/ 右端 162.7 N（raw 75）；shot 16 左端 168.9 N（raw 77）/ 右端 162.7 N（raw 75）。
- 20:11:05~20:12:16 四发（shot 17~20，同 pitch=89.60 mm）：第3发 shot 19 与第4发 shot 20 **也正中靶心**；shot19 L 166.9/R 162.7 N，shot20 L 166.9/R 162.7 N；shot 20 前 5o Aim 步 `yaw_target` 112.21→111.34 rad（Δ≈-0.87 rad≈0.053°），每发前 flags=7、dir=0、fault=0。
- 回退项 A（`ParamId 45=0` 视觉冻结）：20:25:26~20:26:34 shots 25~28 自动连发，`yaw_target/yaw_pos=109.80 rad` 全程不动、`fault=0`、`darts 4→0`、不卡 Aim；随后写回 45=945。
- 回退项 B（靶灯关闭/无目标，BIAO 在线 `detected=false`；板 `flags=3`、`online=true`、`has_target=false`）：20:29:30~20:30:40 shots 29~32，`yaw_target/yaw_pos=109.80 rad` 不动、`fault=0`、`darts 4→0`、无 5 s 等待（用户称“一发没中”，无视觉参与符合预期）。
- 小位移再捕获：20:34:16~20:35:27 shots 33~36，用户普通移动靶（未量距离）；最终对中 `yaw_target=121.17 rad`（相对重新开靶对中 118.66 rad 变化 +2.51 rad ≈0.152°≈4 cm@16m；期间 20:33 有 105.95~128.31 rad 大幅来回）；shot 35 前 5o Aim 步 119.79→121.17 rad（Δ≈1.38 rad≈0.084°）；每发前 flags=7、dir=0、fault=0、四发完成。按用户确认记“小位移再捕获通过”。
- 备注：完整 ±280 mm 双向（16 m≈±1°≈±16.5 rad）因当前 yaw 靠正软限位 129.97 rad（当时约 121.17，左移余量约 0.53°≈14 cm；右移 28 cm 余量充足）尚未做；留待后续/25 m 验收。用户 2026-12-23 确认“小位移再捕获通过 + 回退通过”，任务 5o（item 36）关闭。

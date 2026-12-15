# ADR-030: GUI 实测问题修复（事件日志环形缓冲、遥测布局、Demo 回切与道路丢失停车）

- **日期**：2026-12-15
- **状态**：Accepted
- **关联**：[ADR-013](013-workbench-core-experiment-log.md)、[ADR-022](022-active-algorithm-and-world-sensor-slice.md)、[ADR-029](029-world-observation-fidelity-sprint3.md)、`docs/06_WORKBENCH.md`

## 背景

通过 CUA 截图与真实鼠标/键盘操作工作台 GUI 进行人机式验证，发现以下交互与语义问题：

1. 交互工作台事件日志 `max_events=2048` 且满后丢弃新事件；开启传感器/多速率后约 3.4 s 仿真时间即写满。写满后 `Reset` 的 `session_reset` 与新 generation 事件全部被丢弃，EVENT TIMELINE 停留在旧 generation，实验导出缺少新会话记录。
2. 主界面 TELEMETRY 面板固定高度在带 mission 行时裁掉 sensors/collisions/localization 行，关键遥测不可见。
3. Algorithm/Model workspace 的 `Use Active` 切换后，界面没有回到 `DemoVisionAlgorithm` 的入口，必须重启应用。
4. Algorithm workspace 仍只显示 C ABI v1，与已支持的 v2 加载器不一致。
5. 传感器触发无帧步返回的 `DebugOutput.session_generation` 为 0（事件包装代际正确，但 payload 内为 0）。
6. 演示模式中 DemoVision 找不到道路时返回“无命令”，Runtime 按 sample-and-hold 保持上一条速度指令，TestVehicleStub 驶出 3.2 m 场景并持续前进；GUI 无法让演示安全停下。
7. 虚拟雾区/二维码因 `virtual_collidable=true` 产生 `interaction=virtual_task` 的 overlap 事件，界面只显示总数，语义不够清晰。

## 决策

### 1. 事件记录器增加环形缓冲溢出策略
- `ExperimentRecorderConfig` 新增 `ExperimentLogOverflow{kDropNew(默认), kDropOldest}`；默认保持 ADR-013 行为与既有测试；`kDropOldest` 满时淘汰最旧事件并递增 `dropped_events`，`sequence` 保持单调递增。
- `WorkbenchSession` 配置 `max_events=8192` + `kDropOldest`，使交互会话持续滚动记录最新事件；Reset 的 `session_reset` 始终写入。
- `update_timeline` 仅扫描最近最多 400 条新事件，并在序列空间重启时清空旧 UI 时间线；`session_reset` 后新 generation 事件继续追加显示。

### 2. 遥测布局与碰撞语义展示
- 主工作区右栏调整：`telemetry_h=content_h*0.34`、`command_h=content_h*0.14`、遥测行高 16 px，默认窗口下可同时显示 mission、pose、sensors、collisions、localization（含 target timing 时仍满足可用行数）。
- 碰撞遥测行区分 `physical` 与 `virtual_task` 计数并标注未标定，明确虚拟任务叠交事件不等同于实体物理碰撞。

### 3. Demo 算法回切与 ABI 标签
- 主界面 Controls 及 Algorithm/Model workspace 操作栏新增 `Use Demo`，调用既有 `WorkbenchSession::set_active_demo_algorithm()`（经 epoch 隔离与控制权移交）。
- 工作区标题/状态/提示更新为 `C ABI v1/v2`，`algorithm_state.json` 报告 `abi_version=2` 与 `abi_versions_supported=[1,2]`；验证脚本同步更新；`docs/PLUGIN_CONTRACT.md` 补充 v2 契约。

### 4. 无帧 DebugOutput 代际归一化
- `SimulationRuntime::apply_algorithm_result` 在 `result.debug.session_generation == 0` 时以 `bundle.session_generation` 填充，确保传感器触发无帧步的 DebugOutput 与事件 wrapper 代际一致。

### 5. 演示模式道路丢失显式停车
- `DemoVisionConfig` 新增 `stop_when_road_lost`（默认 `false`，保留“无道路 → 无命令”的核心算法契约与测试）；为 `true` 时，收到实际帧且未检测到道路会输出零速/零转角合法指令。无相机帧的传感器触发步仍不输出指令。
- Workbench GUI 构建配置启用 `stop_when_road_lost=true`，避免 TestVehicleStub 持有上一条巡航指令驶出场景。该行为是未标定演示算法的安全策略，不构成官方规则或实车失效语义。

## 理由与替代方案

- 不改 `ExperimentRecorder` 默认策略，避免破坏 ADR-013 已接受语义及重放/测试；交互会话显式选择环形缓冲。
- 不在 Runtime 中硬编码“无命令一段时间自动停车”（官方命令有效期语义未确认）；把安全停车放在演示算法配置项中，保持核心通道 sample-and-hold 语义不变。
- 不把 `virtual_collidable` 虚拟任务叠交从碰撞检测器移除（场景 schema 明确包含虚拟任务域），而是通过遥测区分 physical/virtual_task 并保留事件 `interaction` 字段。

## 后果与已知限制

- 事件日志仍为有界内存日志；长会话导出包含最近 8192 条事件并记录 `dropped_events`。完整长时间回放仍需文件/二进制分段落盘（后续工作）。
- 虚拟雾区/二维码仍可配置为 `virtual_collidable` 产生任务域 overlap 事件；是否在特定实验场景关闭由场景数据决定，不视为物理碰撞。
- 实车/真实动力学、定位与传感器标定仍为 BLOCKED（A11/A12）。

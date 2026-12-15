# ADR-031: 实验 Manifest v2 与离线回放工作区

- **日期**：2026-12-15
- **状态**：Accepted
- **关联**：[ADR-013](013-workbench-core-experiment-log.md)、[ADR-018](018-graphical-workbench-main-workspace.md)、[ADR-023](023-unified-async-workspace-service.md)、[ADR-030](030-gui-usability-and-log-fixes.md)、`docs/06_WORKBENCH.md`、`docs/08_DELIVERY_AND_TESTS.md`（A13）

## 背景

既有实验记录只保存有限元数据（场景 id/JSON、算法 id、部分观测/指令/碰撞配置），且 GUI 只能查看实时会话，无法加载历史 `experiment.json` 回放事件、切换 generation、定位时间或查看已录制像素帧；产品面仍缺“完整实验复现元数据 + 可操作离线回放”。同时实测录制默认不保存像素，回放无法显示画面。

## 决策

### 1. Experiment Manifest v2
- `WorkbenchMetadata` 增加 `renderer_config_json` 与 `algorithm_config_json` 嵌入槽；`WorkbenchSession` 填入完整渲染/显示/拍屏/雾光学/车载相机/二维码资产键与 DemoVision 参数。
- `WorkbenchController` 生成的 metadata 标记 `manifest_version=2`，并在 `run_config` 中补齐：
  - sensors（IMU/编码器/各距离传感器/物理大气雾/缓存过期，标 `calibrated=false`）；
  - localization（采样周期/延迟/噪声/偏置/OU 漂移/丢包/默认不向算法暴露，标 `calibrated=false`）；
  - target_timing、entity_dynamics（motions + paths waypoints）、sensor_triggered_algorithm、control_handoff；
  - collisions、observation、command 现有字段；
  - renderer（来自工作台）与 algorithm_config（来自工作台）。
- `mission` 元数据补充 `schema_version` 与完整 `rules` 数组（id/type/zone/target/duration/event_label/repeat）。
- `recording` 增加 `overflow`（drop_new/drop_oldest），与 ADR-030 环形缓冲一致。

### 2. 可选像素录制
- `WorkbenchSessionConfig::record_frame_pixels` 与 CLI `--record-frame-pixels=on|off` 透传到 `WorkbenchConfig.record_frame_pixels`（仍受 8 MiB 字节预算约束），使回放可展示真实录制帧而不是伪造画面。

### 3. Replay Workspace（离线回放页）
- 新增无 GL 依赖的 `ReplayWorkspace`（`src/workbench_ui/replay_workspace.*`）：
  - 使用核心严格加载器 `load_experiment_log_from_file()`；未配置/加载成功/错误三态；
  - 解析并展示 manifest 摘要（场景、算法、模型、构建、车辆标定状态、任务、模式、传感器/定位/碰撞/目标时序、录制与确定性说明）；
  - 按 session generation 过滤事件（默认最新 generation），支持循环切换；
  - 时间游标 `set_cursor_time/seek_relative/seek_start/seek_end/step_event`，播放 `toggle_playing/advance_playback`（1x 墙钟推进，到末尾自动停止）；
  - 找到游标前最近的 observation 事件，解码 `frame_pixels_base64`（支持 RGB8/BGR8/Gray8）供 **REPLAY OBSERVATION FRAME** 显示，并明确标记“离线证据，非实时”；
  - `state_json()` 输出加载状态/代际/游标/选中事件/帧预览信息，供自动验证。
- GUI 新页 `page=3`（CLI `--page=replay`、`--replay-log=<experiment.json>`、快捷键 `P`、主界面 `Replay` 按钮）：
  - 左：录制帧预览 + 事件列表（游标前缀高亮，使用真实事件 summary）；
  - 右：两行控制（Main/Reload/Gen/Play、Prev/Next/±100ms/Start/End + 可点击拖动时间条）、manifest 信息、选中事件 payload（base64 截断显示）。
- 自动模式输出 `replay_state.json`，新增 `tools/poc/verify_replay_workspace.py` 校验截图/状态/帧解码。

## 理由与替代方案

- 不将回放耦合到实时 `WorkbenchSession`/Renderer：回放是离线只读证据查看，复用严格核心日志格式与已有 generation 过滤，避免伪造实时帧或污染世界状态。
- 不要求默认录制原始像素：保持日志体积可控；需要视觉回放时显式 `--record-frame-pixels=on`，仍受字节预算约束。
- 不新增独立回放二进制：复用工作台窗口/页面切换与现有渲染字体/画布组件，减少入口碎片。

## 后果与已知限制

- 回放仅重放已记录事件、命令参数与已录制像素帧；未保存完整世界快照/实体渲染，因此不能在回放中重新渲染任意视角或重建主体像素（除非录制了对应帧）。
- 回放按墙钟 1x 推进，不支持可变倍速/逐帧步进到物理步；未实现事件类型过滤/搜索与二进制分段日志。
- Manifest 记录的是配置与摘要，不包含依赖库二进制哈希；真实光学/传感器标定仍为 UNCALIBRATED（A12 BLOCKED）。

# ADR-018: 图形化工作台主界面（raylib 自绘多面板）

- **日期**：2026-12-14
- **状态**：Accepted（主工作区切片；模型工作区/编辑器/场景编辑仍待后续）
- **关联**：`docs/03_WORLD.md`、`docs/05_INTEGRATION.md`、`docs/06_WORKBENCH.md`、`docs/08_DELIVERY_AND_TESTS.md`、[ADR-013](013-workbench-core-experiment-log.md)、[ADR-017](017-formal-renderer-observation-chain.md)

## 背景

无头 `WorkbenchController`、实验日志与正式渲染/观测链路已具备，但缺少可见、可交互的主工作区：无法直接观察世界视图、比赛显示、真实算法输入与中间结果、遥测/指令溯源/时间线，也无法通过界面运行/暂停/单步/重置、实时调整算法参数或保存实验。此前渲染器还独占 raylib 窗口，无法与 UI 共享 GL 上下文。

## 决策

1. **可选图形工作台目标**：
   - 新增构建选项 `FOGRE_BUILD_WORKBENCH_GUI`（默认 OFF，启用时自动启用 `FOGRE_BUILD_RENDERER`），生成 `fogrescue_workbench_gui` 可执行程序；默认核心构建与 CI 仍不依赖 raylib/OpenGL。
   - 采用 raylib 自绘多面板，不引入 Qt/ImGui 等新依赖；UI 文本使用 ASCII 英文标签，不提交字体文件；可选 `--font=<path>` 仅加载本地 ASCII 字体，失败回退默认字体。
2. **渲染器共享窗口**：
   - `RendererConfig` 新增非破坏性字段 `use_existing_window=false`；为 true 时复用调用方已初始化的 raylib 窗口/GL 上下文，不调用窗口配置/初始化/关闭函数，未就绪时抛 `RenderInitError`。
   - 调用方保证 `WorldRenderer` 与 UI 纹理在 `CloseWindow()` 之前释放；离屏视图渲染与纹理上传在 `BeginDrawing()` 之前完成，UI 绘制在 `BeginDrawing/EndDrawing` 内。
3. **算法实时调参**：
   - `DemoVisionAlgorithm::set_config` 与构造函数共用有限性/范围校验；验证失败抛 `std::invalid_argument` 且保留旧配置，`on_reset()` 保留当前配置。
   - 工作台通过 `WorkbenchController::apply_parameter_change` 应用并记录 `parameter_change` 事件；仅成功变更产生事件。
4. **`WorkbenchSession` 会话编排（`src/workbench_ui/`）**：
   - 持有场景、`TestVehicleStub`、`DemoVisionAlgorithm`、`WorkbenchController`、`WorldRenderer`、`RenderObservationSource`；使用同步确定性算法模式。
   - `advance_one_physics_step()` 严格执行 `run_step()` → `RenderObservationSource::advance(snapshot, now, generation)` → `submit_frame()`，逐物理步推进渲染刷新/拍屏；UI 倍率与追赶只决定调用次数，不改变仿真时序语义。
   - `reset_session()` 重置 controller 与观测源到 t=0、清空视图/拍屏/观测缓存并保留原运行/暂停状态；观测面板只展示当前 generation 的已交付帧，DebugOutput 必须同时匹配 `source_frame_id` 与 `session_generation`，否则显示缺失/等待而不复用旧框。
   - 墙钟 `dt` 上限 100 ms，每 UI 帧最多 100 物理步并丢弃多余追赶债务；速度倍率 x1/x2/x5；活动视图按墙钟约 12.5 Hz 节流（切换标签/重置立即渲染）。
   - 运行时管线参数（seed、观测/指令延迟抖动、高斯噪声 sigma）通过命令行在启动时固定并写入实验元数据；首版界面只读展示，实时参数仅限经校验的算法配置。
5. **主工作区界面**：
   - 顶部状态栏：`SYNTHETIC`、场景 id/status、车辆模型与 `UNCALIBRATED`、`OPTICS UNCALIBRATED`、算法名与 `RUNNING/PAUSED`、仿真时间/generation/健康状态；窄窗口使用紧凑徽标避免重叠。
   - 主视图标签：Developer / Referee / Competition Display / Vehicle Camera / Capture Camera；明确标注分辨率、`debug_overlay` 与 `algorithm_input`；Developer 调试叠加绝不进入算法观测。
   - 算法观测面板：最新已交付帧（`kScreenCapture`、固定 720×540）与非调试叠加的真实 `DebugOutput` 检测框/文字；显示 frame id、generation、age/latency 与匹配状态。
   - 右侧 Inspector：完整遥测（队列/丢弃/延迟/算法耗时/车辆/任务/位姿）、最新指令原值→噪声→生效值与时间戳、同时间轴速度与观测时延曲线、有界事件时间线（增量摘要缓存、滚轮滚动、裁剪）。
   - 控件：Run/Pause、Step、Reset、速度倍率、保存实验 JSON/CSV、算法参数加减按钮；快捷键 Space/S/R/1–5/Tab/F5/F6。
   - 所有内容矩形按窗口重算、面板内容使用 scissor 裁剪，图像等比适配，曲线处理空/恒定数据，极小窗口安全降级。
6. **自动验证模式**：
   - `--auto-steps=N`、`--auto-param=name=value`、`--auto-reset`、`--tab=0..4`、`--screenshot=<png>`、`--hidden` 使用与 UI 按钮相同的会话 API 执行固定物理步，再将完整 UI 绘制到固定尺寸离屏 `RenderTexture2D` 读回 PNG（不依赖隐藏窗口屏幕抓取），并写出 `workbench_state.json` 与实验 JSON/CSV。
   - 新增 `tools/poc/verify_workbench_gui.py` 校验截图尺寸/非空/多色、未标定标识、遥测、最新观测 source/尺寸/generation、DebugOutput 匹配、指令溯源、参数变更事件、重置 generation 语义与实验 JSON/CSV。

## 后果与限制

- 提供真实图形主工作区，覆盖运行/暂停/单步/重置、五类视图、观测与中间结果、遥测/指令溯源/时间线/曲线、实时算法调参与实验保存；默认核心 CI 不受影响。
- 本地验证见 `docs/reports/2026-12-14-graphical-workbench-main-workspace.md`：Windows 30/30 tests passed；WSL Sanitizer 26 passed + 4 skipped；GUI 自动模式在 1600×900/1280×720 截图与状态/实验校验 PASS，参数变更与 Reset 新 generation 验证 PASS，五标签页截图互异。
- 已知限制（如实保留）：
  - Linux/WSL 图形工作台未运行（NOT RUN）；
  - 交互式窗口仅做启动烟测，鼠标/键盘点击未做自动化 GUI 驱动测试（按钮动作与自动模式共用同一会话 API）；
  - 模型工作区、内置代码编辑器、场景可视化编辑与回放界面未实现；
  - 运行时管线配置不支持界面内热重建，需带新命令行参数重启；
  - 光学/屏幕/拍屏与车辆模型仍未标定（`optics_calibrated=0`、`calibrated=0`），A11/A12 保持 BLOCKED。

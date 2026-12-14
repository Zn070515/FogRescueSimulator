# 图形化工作台主界面设计规格

- **日期**：2026-12-14
- **状态**：Accepted（设计已经用户确认并完成两轮自审修订）
- **关联**：`docs/03_WORLD.md`、`docs/05_INTEGRATION.md`、`docs/06_WORKBENCH.md`、`docs/08_DELIVERY_AND_TESTS.md`、[ADR-013](../../adr/013-workbench-core-experiment-log.md)、[ADR-017](../../adr/017-formal-renderer-observation-chain.md)

## 1. 目标与边界

- 新增可选图形化工作台可执行程序 `fogrescue_workbench_gui`，构建开关 `FOGRE_BUILD_WORKBENCH_GUI`（默认 OFF；启用时强制启用 `FOGRE_BUILD_RENDERER`）。
- 使用 raylib 自绘多面板界面，不新增 Qt/ImGui/网络依赖；默认核心构建与 CI 不启用 GUI/raylib。
- 本轮只交付主工作区；模型工作区、内置代码编辑器、场景可视化编辑、回放界面留待后续。
- UI 文本全部使用 ASCII 英文标签；不承诺 CJK 字体渲染，也不向仓库提交字体文件。可选 `--font <path>` 仅用于加载本地 ASCII 字体。
- 顶部与元数据持续醒目标识 `SYNTHETIC`、实验规则状态、`TestVehicleStub UNCALIBRATED`、`OPTICS UNCALIBRATED`；不得将合成世界或未标定仿真表述为真实/已标定结果。

## 2. 模块与改动

### 2.1 渲染器共享窗口支持（非破坏性扩展）

- `RendererConfig` 新增 `bool use_existing_window = false;`。
- 为 true 时 `WorldRenderer` 不再调用 `SetTraceLogLevel/SetConfigFlags/InitWindow/CloseWindow`，要求 `IsWindowReady()` 已为 true，否则抛出 `RenderInitError`；隐藏窗口尺寸校验仅在自身持有窗口时执行。
- 自身持有窗口的既有行为（默认 false）保持不变。
- 调用方保证 `WorldRenderer` 与所有 UI 纹理在 `CloseWindow()` 之前析构；渲染器离屏视图绘制与纹理上传在 `BeginDrawing()` 之前完成，UI 绘制在 `BeginDrawing/EndDrawing` 内完成。

### 2.2 算法实时调参

- `DemoVisionAlgorithm` 新增 `set_config(DemoVisionConfig)`，与构造函数复用同一有限性与范围校验；失败抛 `std::invalid_argument` 且不改变现有配置。
- 工作台通过 `WorkbenchController::apply_parameter_change(name, value_json, apply)` 应用界面变更并记录 `parameter_change` 事件；仅在校验与回调成功后记录事件，失败只更新状态栏错误提示。
- 算法 `on_reset()` 继续只重置帧计数，当前配置在 Reset 后保留；补充 `core.demo_vision` 单测。

### 2.3 新增 `src/workbench_ui/` 可执行模块

- `workbench_session.hpp/.cpp`：
  - 持有加载场景、`TestVehicleStub`、`DemoVisionAlgorithm`、`WorkbenchController`、`WorldRenderer`、`RenderObservationSource`。
  - 配置：固定 2.5 ms 物理步；观测管线延迟/抖动；指令延迟/抖动/噪声；seed；显示刷新与拍屏周期/相位（刷新相位 0、拍屏相位 0，同刻先刷新后拍屏，校验启动顺序）；场景 QR 资产映射；360×240 以上固定视图输出（默认 720×540）；显示配置 960×720；拍屏配置 720×540（曝光/读出/畸变实验参数）。
  - `advance_one_physics_step()`：严格执行 `controller.run_step()` → `source.advance(runtime.current_snapshot(), runtime.now_ns(), runtime.generation())` → `controller.submit_frame()`；每物理步只调用一次，倍率/追赶只决定 UI 帧内调用次数。
  - `reset_session()`：`controller.reset(0)`、`source.reset()`，清空最新拍屏/观测/调试/视图缓存；若重置前为暂停态则显式恢复暂停。
  - `apply_algorithm_parameter()`：验证并更新算法配置、调用 `apply_parameter_change` 记录事件。
  - 缓存最新直出视图（按活动标签按需渲染并由 UI 层墙钟节流）、最新拍屏原始帧、最新已交付观测帧（校验 `is_current_for(generation)`）及其匹配 DebugOutput（同时匹配 `source_frame_id` 与 `session_generation`；找不到则标明缺失/stale，绝不沿用旧框）。
  - 提供实验保存（JSON/CSV）、遥测快照、事件列表、曲线所需运行时历史访问；同步确定性算法模式，不使用异步 worker。
  - 命令行配置参数（seed、观测/指令延迟、抖动、噪声 sigma、场景、QR 资源、输出目录）在启动时固定并写入实验元数据；首版界面只读展示，不重建运行时管线。
- `ui_canvas.hpp/.cpp`：
  - ASCII 文本绘制（按需加载 `--font`，使用 `DrawText`/`DrawTextEx` 与文本宽度测量）、面板/按钮/标签/曲线/图像等比适配/检测框叠加/裁剪辅助。
  - 纹理缓存：维度不变时 `UpdateTexture`，否则重建并卸载旧纹理；所有纹理在窗口关闭前释放。
- `main.cpp`：
  - 命令行：`fogrescue_workbench_gui <scene_json> <out_dir> [label=qr.png ...] [--seed N] [--obs-delay-ms F] [--obs-jitter-ms F] [--cmd-delay-ms F] [--cmd-jitter-ms F] [--speed-sigma F] [--steer-sigma F] [--window WxH] [--font path] [--auto-steps N] [--auto-param name=value]... [--screenshot path] [--hidden]`。
  - 交互窗口：`InitWindow`（可缩放）→ 创建 `WorkbenchSession`（渲染器 `use_existing_window=true`）→ 主循环处理输入、按墙钟推进、上传新帧纹理、绘制 UI；退出时先销毁会话/纹理再 `CloseWindow()`。
  - 帧推进：墙钟 `dt` 钳制上限 100 ms；速度倍率循环 x1/x2/x5；每 UI 帧最多推进固定步数（上限 100）并丢弃多余墙钟债务，避免追赶螺旋；暂停冻结世界时间；`Step` 在暂停态执行一步并保持暂停（若运行中先暂停再单步）；`Reset` 保留运行/暂停状态。
  - 自动演示模式（用于验证）：按与 UI 按钮相同的会话方法执行 `--auto-steps` 步；可执行 `--auto-param` 变更；将一帧完整 UI 绘制到固定尺寸离屏 `RenderTexture` 并读回为 PNG（不依赖隐藏窗口屏幕抓取）；写出 `workbench_state.json`、`experiment.json`/`experiment.csv`；任一步失败显式非零退出，绝不生成占位图。

## 3. 界面布局与交互

- **顶部状态栏**：`SYNTHETIC`、场景 id/status、车辆模型与标定状态、光学未标定、算法名与 `RUNNING/PAUSED`、仿真时间（ms/s）、generation、healthy。
- **主视图区**：标签 Developer / Referee / Competition Display / Vehicle Camera / Capture Camera；图像等比适配显示，标注固定分辨率、`debug_overlay` 与 `ALGORITHM INPUT` 属性；视图仅活动标签渲染，墙钟约 10–12 Hz 节流，切换标签立即渲染。
- **算法观测面板**：显示最新已交付观测帧（不是拍屏原始帧），标注 `source`、`frame_id`、`capture_time`、`age_ms`、`generation`；仅在存在匹配 DebugOutput 时叠加检测框/标签，并显示算法文字输出与墙钟耗时；不匹配/未交付时显示等待或缺失提示。
- **Inspector / 遥测面板**：帧年龄、观测延迟/排程滞后、队列深度/拒绝/丢弃、观测与指令计数、错误数、车辆位姿、任务状态/事件；最新指令原值→扰动→生效值与 target/actual 时间戳。
- **时间线**：有界事件列表，增量解析新事件为摘要（不在每帧重解析全部日志），按 sequence 缓存，支持鼠标滚轮滚动与裁剪；显示时间、generation、类型和摘要。
- **曲线**：同时间轴比较速度原值/生效值（m/s）与图像年龄/观测延迟（ms）；空数据、恒定值、时间回退（Reset）显式处理并标注单位/图例。
- **控制栏与快捷键**：Run/Pause（Space）、Step（S）、Reset（R）、视图 1–5 / Tab、保存实验 JSON/CSV（F5/F6）；按钮点击与快捷键共用会话 API。
- **实时参数**：巡航速度、减速速度、转向增益（带校验），显示当前值；变更记录 `parameter_change` 事件。
- **布局边界**：面板矩形每帧按窗口重算并钳制最小尺寸；内容使用 `BeginScissorMode` 裁剪；极小窗口不崩溃、不发生坐标除零。

## 4. 验证与文档

- 默认核心构建/CI：新增 `core.demo_vision` 的 `set_config` 成功/失败/重置保留测试；其余核心测试不变。
- 可选 Windows 渲染/工作台构建：
  - 构建并运行 `--auto-steps N --auto-param ... --screenshot ...` 隐藏窗口自动演示，输出真实离屏 UI 截图、`workbench_state.json` 与实验日志。
  - 新增 `tools/poc/verify_workbench_gui.py` 校验：截图尺寸与内容非空/多色、状态 JSON 的未标定标识、telemetry、最新观测 source/frame_id/generation 与观测帧像素尺寸、最新指令溯源、实验事件包含 `frame_submit`/`observation`/`effective_command`/`parameter_change`、参数变更后后续生效指令 `original_speed_mps` 反映新配置、实验 JSON 可解析。
  - 手动/脚本检查交互快捷键路径通过同一会话 API 覆盖（自动模式调用同一方法）。
- 运行 Windows 默认构建 31 项 CTest、WSL sanitizer、`lint_cpp.py`、`check_docs.py`、审阅架构门禁、基线校验；追加 ADR-018 与验证报告并更新 README/docs 索引。
- 明确记录：Linux GUI NOT RUN、模型工作区/内置编辑器/场景编辑未实现、光学/车辆未标定、A11/A12 BLOCKED。

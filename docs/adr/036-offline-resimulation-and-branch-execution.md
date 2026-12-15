# ADR-036: 离线确定性重仿真与替换算法分支执行

- **日期**：2026-12-15
- **状态**：Accepted
- **关联**：`docs/04_TIME_AND_FIDELITY.md`、`docs/05_INTEGRATION.md`、`docs/06_WORKBENCH.md`、[ADR-031](031-experiment-manifest-v2-and-replay-workspace.md)、[ADR-033](033-system-semantics-sprint.md)、[ADR-035](035-binary-frame-store-and-replay.md)

## 背景

此前 Replay Workspace 仅支持加载历史事件、切换 generation、时间轴定位与查看已录制帧/原始指令，不能重新执行实验或替换算法做反事实对比；Manifest v4 已包含完整场景、运行配置、资产身份与外部状态契约，FGFS 侧车已分离像素持久化。确定性同步运行时（固定步长、固定 seed、命名随机流、固定帧输入时序）具备离线可重放条件，可把回放从只读证据查看器扩展为可重执行实验平台的最小核心切片。

## 决策

### 1. 重仿真计划与 Manifest 重建（`core/resimulation`）
- 新增 `include/fogrescue/core/resimulation.hpp`、`src/core/resimulation.cpp`：`load_resimulation_plan()` 读取实验日志、Manifest 与同目录 FGFS 侧车并严格校验，`run_resimulation(plan, algorithm, algorithm_id)` 在全新 `WorkbenchController`/`SimulationRuntime` 上重执行并对比。
- 计划加载验证与重建：
  - 拒绝 `dropped_events > 0` 的不完整日志；拒绝非 `deterministic_synchronous`（异步 worker/wall-clock 调度不可重放）；拒绝 `parameter_change` 与运行开始后的 `active_algorithm` 切换事件（无法通用重建中途 UI 变更；开始时 setup 事件忽略）。
  - 由 `metadata.scenario_json` 严格加载 `SceneDefinition`；由 `run_config` 重建 `SessionConfig`（physics_step_ns/master_seed）、观察管线（延迟/抖动/容量/overflow/order_policy）、指令通道（延迟/抖动/容量/overflow/噪声 sigma）、sensors（IMU/encoder/range_sensors/atmospheric_fog/max_sample_age_ns）、localization（全部噪声/偏置/OU/丢包与是否暴露给算法）、collisions、target_timing（enabled/service_time/realtime/mode）、multirate、entity_dynamics（motions/paths）、virtual_frame_transform、virtual_task_pose_source、sensor_triggered_algorithm、control_handoff 与 mission rules。
  - `build_metadata_json` 在 Manifest v4 内补充记录 `run_config.target_timing.mode` 与 `run_config.observation.order_policy`（向后兼容可选字段；旧日志缺省分别回退 `execution_service` 与 `drop_stale_frame_id`）。
  - 车辆仅支持 Workbench 当前使用的 `TestVehicleStub`（未标定非物理替身，`test_speed_scale=1.0`）：由 `renderer.initial_virtual_vehicle_pose` 经 `virtual_frame_transform` 解析逆变换恢复初始物理位姿（`scale > 0`、有限值校验）；其他车辆模型显式拒绝；`TestVehicleStub` 缺初始位姿元数据时拒绝加载而非猜测。无车辆模型日志保持无车辆运行。
  - 重建的 `WorkbenchConfig.metadata` 保留 scenario/algorithm/model/renderer/algorithm_config/assets 字段；重仿真自身默认不写内联像素或侧车（输出日志是执行结果证据，若要继续作为重仿真输入需另行开启帧录制）。

### 2. 输入帧语义与缺失处理
- 仅重放 `frame_submit` 结果原为 `accepted` 的帧；`rejected_full`/`stale_generation` 等显式拒绝（避免把被丢弃/队列满输入误当有效帧）。
- 像素来源优先按观测事件的 `frame_store` 引用读取 FGFS 侧车（校验 record_index 存在、frame_id/generation/尺寸/格式、引用 payload_bytes/CRC 与侧车记录一致，读取载荷校验 CRC-32）；旧日志支持内联 Base64 像素（校验格式/通道/stride/字节数）。禁止任何合成/空白像素替代；已交付观测缺像素（如 `--frame-store-stride>1` 或预算淘汰）直接影响重放时显式报错。
- 末尾仅有 `frame_submit` 而无任何对应观测事件的 trailing pending 帧（录制停止时尚未交付/没有像素）可安全跳过：只允许构成提交序列的后缀，记录 warning 与 `skipped_pending_frame_ids`，并在基线对比中排除这些 `frame_submit` 事件；若缺失帧之后仍有可重放帧则拒绝。
- 注入 `Frame` 使用原始 `frame_id`、`capture_time_ns`、`delivery_time_ns`（原提交时最早可用时刻，ObservationPipeline 以其计算 ready time + base delay + jitter）与观测事件记录的 source；session generation 绑定新运行时当前 generation。事件时间必须与物理步长网格对齐，并受最大步数上限保护。

### 3. 重执行与事件对比
- 选定 generation（默认最高 generation，或显式 `--generation=N`）；起始时间取该 generation 的 `session_start`/`session_reset` start_ns。目标 generation 非 1 或起始非 0 时先调用 `WorkbenchController::reset(start_ns)` 复现重置后的算法/随机流/传感器/世界状态；按原始提交时间逐步推进并注入帧，最后推进到该 generation 最大事件时间。
- 对比双方按 `(sim_time_ns, sequence)` 稳定排序，仅比较确定性事件：`frame_submit`、`observation`、`debug_output`、`algorithm_timing`、`effective_command`、`mission_event`、`collision`、`error`（排除 `session_start`/`session_reset`/`active_algorithm`/`parameter_change`）。
- 归一化剔除运行环境/身份字段与挂钟量：顶层 `session_generation`；`frame_submit.delivery_time_ns`；observation 的像素存储字段（`frame_pixels_recorded`/`base64`/`frame_store`/省略原因）；`algorithm_timing.wall_duration_ns` 与 `target_deadline_missed`（realtime 挂钟相关）。输出 `matches_original`、原/生事件数、匹配/不匹配数、前 10 条差异（双方归一化事件 JSON）、warnings、生成日志 JSON 与 `comparison_json`。
- 替换算法通过调用方传入任意 `IAlgorithm&` 实现：相同算法可验证确定性复现；替换为 C ABI 插件/模型算法即得到同输入下的反事实分支结果。

### 4. CLI 与工具链
- 新增 `poc/resim` 目标 `fogrescue_resim`（默认构建并安装到 Developer Preview 的 `bin/`）：
  - `fogrescue_resim <experiment.json> [--generation=N] [--algorithm=demo|plugin|model] [--plugin=<lib>] [--model-backend=onnx|tflite --model-profile=<json> --model-path=<model> --runtime-library=<lib>] [--out=<resim_experiment.json>] [--report=<comparison.json>] [--require-match]`
  - `--algorithm=demo` 从 Manifest `run_config.algorithm_config.demo_vision` 解析参数并构造 `DemoVisionAlgorithm`；`plugin` 通过 `DynamicAlgorithm` 加载 C ABI 共享库；`model` 加载 `ModelProfile` 并构造 ONNX/TFLite 算法。`--require-match` 在不匹配时返回非零退出码。

## 后果与已知限制

- 仅支持 `deterministic_synchronous` 运行；异步 worker 模式、中途参数修改、中途切换算法、日志事件被环形缓冲丢弃、被拒绝的帧提交、已交付帧缺少像素（包括 FGFS 侧车预算淘汰/抽帧）均显式拒绝或不可匹配。
- 重仿真复用录制的观测帧像素作为算法输入，不重新渲染光学/拍屏链路，也不重建任意时刻的完整世界状态快照或分支状态保存；传感器/定位/动态实体/碰撞/任务事件由 Manifest + seed 重新计算，因此重放对象是“相同输入帧 + 相同配置的确定性运行时”。
- 车辆仅支持未标定 `TestVehicleStub`（默认速度比例 1.0），不代表实车动力学；A11/A12 保持 BLOCKED。
- 归一化对比排除挂钟耗时与 realtime deadline miss；跨架构浮点微小差异可能造成精确匹配失败（当前行为探针等价，但重仿真比较采用精确 JSON 值匹配）。
- 重仿真输出日志默认不记录像素；若需对新分支再次重仿真，需在产生该实验时开启帧侧车/内联录制。

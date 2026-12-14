# ADR-013: W4 无头工作台核心与实验记录/回放

- **日期**：2026-12-14
- **状态**：Accepted（W4 核心切片；图形界面与算法构建/模型工作区界面仍待后续）
- **关联**：`docs/06_WORKBENCH.md`、`docs/08_DELIVERY_AND_TESTS.md`（W4、A13）、[ADR-010](010-async-algorithm-worker.md)

## 背景

W4 工作台需要支持运行/暂停/单步、调参、日志与可见遥测，A13 要求保存运行配置、事件与观测并保持重放时序，同时记录确定性范围与非确定性限制。此前 `SimulationRuntime` 已有队列/算法状态，但未向工作台暴露观测管线/指令通道遥测，也缺少实验记录导出、重放游标和暂停态单步控制。

## 决策

1. **补充运行时遥测访问器**：`SimulationRuntime` 暴露观测管线与指令通道的队列深度、满载拒绝、丢弃、旧代际拒绝/丢弃计数，供工作台显示，不改变既有因果关系。
2. **实验日志 `ExperimentRecorder` / `ExperimentReplay`**：
   - 有界事件记录（默认上限 4096，满时丢弃最新事件并计数 `dropped_events`）；
   - 事件包含 `sequence`、`sim_time_ns`、`kind`、`payload`（严格合法 JSON）；
   - 支持 `export_json` / `export_csv` 与文件保存、`load_experiment_log_from_json/file` 严格校验（schema_version=1、未知字段拒绝、sequence 严格递增）；
   - `ExperimentReplay` 保持原始记录顺序，支持 `pop_next`、`pop_until`、`reset`；
   - 提供 base64 编解码用于可选原始观测像素缓存（受字节预算约束）。
3. **`WorkbenchController`**：
   - 组合 `SimulationRuntime`，提供 `run_step`、`step_once`（暂停态单步并保持暂停）、`advance_to`、`pause/resume`、`reset`、`submit_frame`；
   - 参数变更 API `apply_parameter_change(name, value_json, apply_callback)`：先执行回调再记录 `parameter_change` 事件（含 applied 标记）；
   - 实验元数据记录场景 id/原始场景 JSON、算法/模型标识、构建版本、seed、物理步长、观测/指令延迟抖动与噪声配置、算法执行模式、确定性范围说明；
   - 每次步进后增量捕获 observation / debug_output / algorithm_timing / effective_command / error 事件；原始像素仅在启用且有界预算内写入 observation 事件，超出时标记省略原因；
   - `telemetry()` 汇总模拟时间、generation、暂停/健康状态、队列深度/拒绝/丢弃、观测数量、指令原值/噪声/生效值计数、帧年龄、观测延迟/排程滞后、算法墙钟耗时与日志计数；
   - `reset` 开启新 generation、清空运行时遥测计数但保留实验日志并记录 `session_reset` 事件；旧 generation 帧提交返回拒绝并记录 `stale_generation`。
4. **无头演示**：新增 `poc/workbench_demo` 可执行程序，使用确定性合成测试帧（明确标注非世界渲染替代）驱动 `DemoVisionAlgorithm`，执行暂停/单步/继续并导出实验 JSON/CSV。

## 后果与验证

- 无头工作台核心可用于自动化实验、遥测、记录与重放；完整图形界面、算法构建/热重载界面与模型工作区界面尚未实现，不视为 W4 全部完成。
- 本地验证见 `docs/reports/2026-12-14-w4-workbench-core.md`（Windows 23/23 tests passed，`core.workbench` 164 checks；WSL Sanitizer 20 passed，3 skipped；无头演示输出 10 次观测/10 条生效指令/51 条事件）。
- 确定性边界：固定 seed 的同步模式在仿真时间上可重现（测试对比两次运行的非墙钟事件一致）；墙钟耗时与异步 worker 调度不具备确定性，元数据中显式说明。

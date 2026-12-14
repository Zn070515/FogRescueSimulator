# ADR-005: 算法观测隔离与同步执行模式

- **日期**：2026-12-14
- **状态**：Accepted
- **关联**：`docs/03_WORLD.md`（世界唯一权威、正式算法只接收合规观测）、`docs/04_TIME_AND_FIDELITY.md`（异步结果隔离）、`docs/05_INTEGRATION.md`（AlgorithmLifecycle）、`docs/08_DELIVERY_AND_TESTS.md`（A07/A11/A12）

## 背景

初步代码审查指出三个需要明确的问题：

1. 运行时尚未实现车辆运动反馈闭环（渲染观测→算法→指令→车辆运动→新观测）。
2. `IAlgorithm::on_init` 曾接收 `SceneDefinition const&`，使算法初始化阶段可直接访问场景实体、标签与位置等世界真值，不符合“正式算法只接收合规观测”的原则。
3. 算法当前在 `SimulationRuntime::step_physics()` 内同步执行，复杂算法可能阻塞仿真推进；需要明确区分确定性同步实验模式与未来异步实时/目标时序模式。

## 决策

1. **移除算法初始化阶段的世界真值暴露**：`IAlgorithm::on_init()` 不接收场景定义、世界状态或任何真值对象。算法只通过 `on_step(ObservationBundle const&, simulation_time_ns)` 获取当前时刻允许的观测（帧像素与采集/交付元数据等）；模型路径、阈值等算法专属配置由算法实现自身（构造函数或配置文件）持有。`SceneDefinition` 仅由 `SimulationSession` 与运行时内部持有，用于世界快照与渲染适配，不经 `IAlgorithm` 接口传出。
2. **明确当前为确定性同步执行模式**：`SimulationRuntime::step_physics()` 在物理步内同步调用算法并将指令提交至扰动通道，适用于确定性实验与核心测试；该模式不模拟真实宿主的异步耗时、目标平台计算时间或超时策略，算法阻塞会推迟仿真步进。异步 worker、latest-wins 调度与 target timing 交付将作为独立设计另行 ADR，不在当前接口中伪造。
3. **车辆运动闭环保持待定**：在车辆动力学参数、轴距、执行器映射与指令语义确认前，不实现车辆运动模型；当前“闭环演示”仅覆盖渲染→观测→算法→指令扰动→生效指令记录，车辆闭环验收 A11/A12 保持 BLOCKED/UNCALIBRATED。

## 替代方案与理由

- 保留 `on_init(scene)` 并约定“算法不要读取真值”：依赖实现自觉，无法在接口层约束信息隔离，已弃用。
- 将场景配置裁剪后传给算法：仍需维护允许字段白名单，且算法可从实体标签/任务信息推断答案；当前不需要该能力，先不暴露。
- 立即引入线程/worker 异步执行：涉及算法线程安全、确定性重放、取消/超时与代际隔离，超出当前垂直切片范围；先以文档与类型约束明确同步模式边界。

## 后果与验证

- `IAlgorithm` 签名变更为 `on_init()`；`RecordingAlgorithm`、`DemoVisionAlgorithm` 及其测试同步更新。
- 运行时构造仍要求非空场景以维护世界快照，但该场景指针不传递给算法。
- 新增测试覆盖算法初始化不依赖场景、异常隔离与运行时闭环行为；Windows MSVC 与 WSL Linux 测试均通过（见 `docs/reports/2026-12-14-w2-w3-runtime-loop.md`）。
- 后续实现异步算法执行时需新增 ADR，并明确 PC 实际耗时与模拟目标耗时的区分、队列容量、丢弃/取消策略及失败隔离。

## 后续更新

- 2026-12-14：根据初步审查反馈移除 `IAlgorithm::on_init(scene)`；确认同步执行模式与车辆闭环边界。
- 2026-12-14：异步算法 worker 模式（latest-wins pending、pause/reset/generation 隔离、wall-clock 耗时记录）已实现，见 [ADR-010](010-async-algorithm-worker.md)；默认仍为确定性同步模式。

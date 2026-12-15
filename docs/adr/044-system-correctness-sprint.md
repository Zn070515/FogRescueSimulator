# ADR-044: 系统正确性冲刺（多速率任务调度与统计、双域实体行为、定位启动/失效回退）

- **日期**：2026-12-15
- **状态**：Accepted（扩展 [ADR-028](028-target-timing-service-model.md)、[ADR-033](033-system-semantics-sprint.md)、[ADR-038](038-c-abi-v3-multirate-task-kinds.md)、[ADR-039](039-experimental-entity-behaviors.md)）
- **关联**：`docs/04_TIME_AND_FIDELITY.md`、`docs/05_INTEGRATION.md`、`docs/06_WORKBENCH.md`、`docs/DEVELOPER_PREVIEW.md`

## 背景

最新一轮审阅（FRS-35–FRS-38）指出四处跨子系统正确性问题：

- **FRS-35（P1）**：Observation/Decision/Control/Emergency 共用执行服务台同一个 latest-wins 等待槽，忙碌时 Decision 会被高频 Control 覆盖，Emergency 也可能在调用前被普通任务覆盖。
- **FRS-36（P1）**：任务触发次数在提交前递增，不能代表任务实际执行；`AlgorithmTimingRecord` 缺少任务类型和释放/开始时间，无帧任务的 `observation_time_ns` 使用应用时间无法计算排队/响应延迟。
- **FRS-37（P1）**：`yield_to_vehicle` 虚拟实体行为接收 Physical Ground Truth 车辆位姿，在非恒等虚实映射下虚拟行人感知错误。
- **FRS-38（P2）**：`VirtualObservedPose` 任务位姿在首个有效定位样本前隐式回退虚拟真值，与渲染器 Hold Last/Initial Pose/Invalid Display 策略不一致。

本次以修复这四项 P0 正确性问题为目标，不新增非必要子系统；保持实验/未标定语义与 A11/A12 BLOCKED。

## 决策

### 1. 按任务类型的执行服务调度（FRS-35）
- `TargetTimingScheduler` 的 `kExecutionService` 模式改为按 `AlgorithmTaskKind` 分区调度：
  - **Observation**：保持独立 latest-wins 等待槽（旧帧被新帧覆盖），不覆盖其他类型。
  - **Decision / Control**：各自独立等待槽；新请求仅在同一类型等待槽内 latest-wins 替换并累计 dropped；周期性任务携带绝对 deadline（Runtime 传入 `release_time_ns + period_ns`，跳过周期仍保留最早释放时间以避免释放时间漂移）。
  - **Emergency**：有界（64）粘性 FIFO 队列，先于所有普通任务、不被 Observation/Decision/Control 覆盖；队列满时拒绝新请求并显式返回 `accepted=false`（Runtime 记为 dropped）。
  - 非紧急任务选择：加权公平 credits（Observation 1 / Decision 1 / Control 2，实验内部权重）保证任一种类不会永久饥饿；本轮有可用 credits 的待处理种类按**最早有效 deadline**（无 deadline 用 release）选择，平局按 Control > Decision > Observation、更早 release、更小 job id 确定性打破。服务台空闲时直接开始的任务不消耗 credits；当所有待处理种类 credits 耗尽时重置权重。
- `submit_task(arrival_ns, task_kind=kObservation, deadline_ns=0)` 扩展 API（默认参数兼容旧调用）；`TargetTimingSubmitResult` 增加 `task_kind/dropped_task_kind/dropped_deadline_missed/accepted`；`TargetTimingEvent`/`TargetTimingCompletion` 增加任务类型、释放时间、deadline 与 `deadline_missed`（完成时间 > deadline）。被替换的等待任务若新到达时刻 ≥ 其 deadline 也计入 deadline miss。
- `kResultLatency` 模式保留 legacy 单 latest-wins 结果槽行为（文档限定为无状态结果延迟实验），但 `submit()` 可携带 task_kind 并对被替换结果标注类型；不复用 execution-service 多等待槽语义。

### 2. 任务生命周期计数与 TimingRecord 元数据（FRS-36）
- 新增 `AlgorithmTaskStats { released, started, completed, dropped, deadline_missed }` 与 `SimulationRuntime::algorithm_task_stats(AlgorithmTaskKind)`：
  - `released`：Runtime 提交/释放任务请求（包括最终被丢弃者）。
  - `started`：获得执行资格/实际调用算法前（同步模式调用前、execution-service 服务开始事件、异步 worker 实际开始原子计数）。
  - `completed`：算法结果产生并进入应用路径（应用/stale 均计入计算完成）。
  - `dropped`：等待槽替换（含 Observation 旧帧、async worker 旧任务、execution-service 各类型等待替换、emergency 队列满拒绝）。
  - `deadline_missed`：完成时目标完成时间 > 周期 deadline，或 realtime 墙钟耗时 > service_time，或被替换时已超过 deadline。
- 旧 `decision_task_steps()/control_task_steps()/emergency_task_steps()` 保留为释放/触发计数（文档明确），新代码/遥测使用 `algorithm_task_stats()`。
- `AlgorithmTimingRecord` 新增 `task_kind`、`release_time_ns`、`start_time_ns`；`observation_time_ns` 对图像帧仍为交付时间，对无图像周期/传感器任务改为任务释放时间（不再使用应用时间）；execution-service 的 `start_time_ns` 等于目标服务开始时间。
- 内部传播：`ExecutionRequest/RunningExecution/PendingResult/Worker::Job` 保存原始释放时间/任务类型；`handle_algorithm_result/apply_algorithm_result` 传递释放与开始时间；Workbench `algorithm_timing` 事件写入 `task_kind/release_time_ns/start_time_ns`，`workbench_state.json.telemetry.task_stats` 导出四类任务完整计数。

### 3. 双域实体行为位姿（FRS-37）
- `EntityDynamicsEngine` 新增 `update_step(time_ns, dt_ns, physical_vehicle_pose, virtual_vehicle_pose)`；`yield_to_vehicle` 按实体所属世界选择：物理实体使用 Physical Ground Truth，虚拟实体使用虚拟层任务位姿。旧单 Pose2D 重载保留（同一姿态用于两域，兼容旧单元测试/调用方）。
- `SimulationRuntime::step_physics()` 顺序调整：车辆步进 → 定位观测/样本更新 → 计算 `VirtualPoseContractState` 与 `virtual_task_pose` → 实体引擎（传入 `next_pose` 与 `virtual_task_pose`）→ 碰撞 → 任务判定 → 提交快照。虚拟任务位姿不可用（Invalid Display）时向虚拟实体行为传入非有限占位姿态（NaN），`yield_to_vehicle` 不会以真值推断距离；物理实体仍使用物理位姿。
- 构造与 reset 时先执行车辆 `on_reset`/提交初始位姿，再计算 `initial_virtual_pose_` 并以双域初始位姿初始化实体状态，保证启动/重置与后续步一致。

### 4. 定位缺失/失效回退策略与虚拟任务一致（FRS-38）
- `RuntimeConfig` 新增 `localization_pose_policy`（默认 `kHoldLast`，与渲染器默认一致）；`WorkbenchSession` 将 `WorkbenchSessionConfig::localization_pose_policy` 传入 Runtime；Manifest `run_config.localization_pose_policy` 记录并在 `fogrescue_resim` 中重建（旧 Manifest 缺省按 `hold_last`）。
- 当 `virtual_task_pose_source == kVirtualObservedPose` 且当前无有效定位样本（启动/未启用/丢失/无效）时：
  - `kHoldLast`：使用最近一次有效虚拟观测位姿；尚无有效样本时使用显式初始虚拟位姿 `initial_virtual_pose_`（不再隐式使用当前虚拟真值）。
  - `kInitialPose`：始终使用初始虚拟位姿，直到出现有效样本。
  - `kGroundTruthFallback`：仅在显式调试策略下回退当前虚拟真值。
  - `kInvalidDisplay`：标记虚拟任务位姿不可用：不调用虚拟碰撞判定（虚拟实体以 inactive 列表传入仅重置碰撞状态，物理碰撞仍按物理真值检测）、跳过该步任务引擎更新（不伪造真值触发）、实体行为接收 NaN 虚拟位姿；`VirtualPoseContractState` 仍保留 ground truth/observed 原始信息但不用于虚拟判定。
- 有效定位样本到达后恢复使用映射后的虚拟观测位姿；`observed_valid=false` 的样本按上述缺失策略处理。

### 5. 测试
- `test_target_timing`：调度器按类型独立槽、Emergency 粘性优先、Observation latest-wins 只替换 Observation、Decision/Control 不会互相覆盖、deadline miss 标志；Runtime 在 25ms 目标服务时间 + 20ms Decision + 5ms Control 下验证 released/started/completed/dropped/deadline_missed 关系、Emergency 释放/开始/完成时间与记录元数据（`task_kind`、`release_time_ns`、`start_time_ns`、无帧 `observation_time_ns == release_time_ns`）、reset 清零。
- `test_entity_dynamics`：双域姿态单元验证（虚拟实体对虚拟近邻让行、不被物理近邻误触发；物理实体相反）；非恒等 `offset_x_m=5` 的 Runtime 集成验证虚拟行人按虚拟任务位姿停下。
- `test_runtime_control`：FRS-38 启动/无样本窗口在 Hold Last/Initial Pose/Invalid Display 下不进入任务区域，显式 GroundTruthFallback 调试策略才触发。
- 既有 48 个 CTest、WSL sanitizer、LoongArch64/QEMU 与行为探针保持通过。

## 后果与已知限制

- 加权公平 credits（1/1/2）与 Emergency 队列上限（64）是实验工程假设，尚未通过 CLI/Manifest 暴露为可配置项；`service_time_ns` 仍不是实测龙芯微架构参数。
- Observation 无周期 deadline，deadline miss 统计主要针对 Decision/Control 与 realtime 墙钟超预算；result-latency 模式仍是 legacy 单 latest-wins 结果队列，不等价于 execution-service 多槽策略。
- Invalid Display 下虚拟任务/虚拟碰撞判定被抑制且任务引擎该步不推进（物理碰撞继续），这是“不伪造真值”的保守语义；官方对定位失效期间的判罚规则仍未确认。
- 实体行为仍为两类实验脚本行为（dwell/yield），不构成完整行人行为机；A11/A12 保持 BLOCKED。

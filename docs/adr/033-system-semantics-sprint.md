# ADR-033: System Semantics Sprint（目标执行语义、虚实位姿契约、多速率任务与实验身份）

- **日期**：2026-12-15
- **状态**：Accepted
- **关联**：`docs/03_WORLD.md`、`docs/04_TIME_AND_FIDELITY.md`、`docs/05_INTEGRATION.md`、[ADR-024](024-offboard-localization-chain.md)、[ADR-028](028-target-timing-service-model.md)、[ADR-029](029-world-observation-fidelity-sprint3.md)、[ADR-030](030-gui-usability-and-log-fixes.md)、[ADR-031](031-experiment-manifest-v2-and-replay-workspace.md)、[ADR-032](032-local-ci-model-runtime-environment.md)

## 背景

上一轮审核确认虚实定位已进入画面、C ABI v2 与 Manifest v2/回放可用，但组合后仍存在系统语义缺陷：

- Target Timing 先真实调用算法再丢弃结果，错误推进有状态算法（如 Kalman/状态机）的内部状态（FRS-25）；且结果队列先接受新到达再结算较早完成事件（FRS-26）；旧 epoch 结果仍可占用目标服务台（FRS-32）。
- 虚拟相机已使用映射后的观测位姿，但虚拟碰撞/任务判定仍直接使用未转换的物理真值位姿（FRS-27）；定位完全失效时渲染器无条件回退真值（FRS-30）。
- 传感器触发仅按“任意传感器 fresh”调用统一 on_step，尚非独立固定周期决策/运控任务（FRS-28）；编码器 reset 未建立初始位姿积分基准（FRS-31）。
- 像素录制预算 8 MiB 不可回收（FRS-29）；Manifest 缺少外部插件/模型/资产哈希与观测源采集周期（FRS-33）；回放时间索引假定日志时间单调（FRS-34）。

## 决策

### 1. Target Timing 双模式（FRS-25、FRS-26、FRS-32）
- `TargetTimingConfig::mode` 新增 `TargetTimingMode`：
  - **默认 `kExecutionService`**：任务先进入单服务台 + 单 pending（latest-wins）队列；仅当 `process_next()` 发出 `kServiceStart` 时才同步调用有状态算法并记录墙钟耗时，`kCompletion` 到达时才应用结果/命令。被替换的 pending 任务永不调用算法。`submit_task()` 返回是否立即获得服务。
  - **`kResultLatency`**：保留旧的结果延迟实验模式（算法在观测到达时立即执行，只延迟/丢弃结果）。
- 修复同时间戳因果顺序：`TargetTimingScheduler` 在接纳新到达之前先结算严格不晚于到达时刻的完成/开始事件；Runtime 在每个物理步处理新观测/结果前先 `drain_target_timing(now)`。`advance_result_latency()` 在提交前推进已到期状态并缓存完成事件供 `poll()` 取出。
- 旧 epoch/generation stale 结果在进入目标服务队列前直接按 stale 记录（`applied=false`，不提交命令、不占用服务台）；epoch 切换清理 execution request/running/completed/pending（FRS-32）。
- `docs/adr/028` 的默认语义由本 ADR 调整为 execution-service，结果延迟保留为显式模式。

### 2. 三态车辆位姿契约与虚拟任务坐标系（FRS-27）
- `world.hpp` 新增 `VirtualPoseContractState` 并纳入 `VirtualState::vehicle_pose`：
  - `ground_truth_pose`：Physical Ground Truth 经显式 `PhysicalToVirtualTransform` 映射后的 Virtual Ground Truth；
  - `observed_pose` / `has_observed_pose` / `observed_valid` / 采样与源时间：场外定位测量映射后的 Virtual Observed Pose；
  - `SimulationSession::step_physics_with_state()` 原子提交物理 pose、任务计数、实体状态与该契约。
- `RuntimeConfig` 新增 `virtual_frame_transform` 与 `virtual_task_pose_source ∈ {kVirtualGroundTruth(默认), kVirtualObservedPose}`（官方判罚位姿来源未确认，因此配置化）：
  - 物理碰撞始终使用 Physical Ground Truth 与物理层实体；
  - 虚拟层碰撞与 Mission 判定使用所选 VirtualFrame 位姿；Observed 模式下无效/未采样时按最近有效观测否则初始虚拟位姿，不使用真值；
  - 虚拟车辆碰撞包络半径按 `transform.scale` 缩放。`CollisionDetector::update()` 新增物理/虚拟双位姿与虚拟半径重载，旧接口保持恒等兼容。
- Renderer 的 GroundTruthFallback 同样经过显式 Physical→Virtual 映射，不再直接使用未转换真值。

### 3. 定位启动/失效策略（FRS-30）
- 新增 `LocalizationPosePolicy { kHoldLast(默认), kInitialPose, kInvalidDisplay, kGroundTruthFallback }`；Renderer 保留包含 `valid=false` 样本的历史，按事件时刻应用策略：
  - HoldLast：保留最近有效观测；首个有效样本前使用配置的初始虚拟位姿；
  - InitialPose：缺失/无效时显示初始虚拟位姿；
  - InvalidDisplay：不渲染场景，输出明确 `LOCALIZATION INVALID` 帧（`RenderedImage.localization_pose_invalid=true`）；
  - GroundTruthFallback：仅调试用，映射后的真值回退。
- Workbench 默认 Hold Last；CLI 新增 `--localization-policy=hold|initial|invalid|truth`；状态 JSON 导出策略与 `localization_pose_invalid/ground_truth_pose_fallback/initial_pose_fallback`。

### 4. 多速率任务调度（FRS-28）
- `ObservationBundle` 新增 `AlgorithmTaskKind { kObservation(默认), kDecision, kControl, kEmergency }`；`IAlgorithm::accepts_task_kind()` 默认仅接受 `kObservation`，旧算法/纯视觉/C ABI 插件调用语义不变。
- `MultiRateScheduleConfig`（默认关闭）配置固定周期 `decision_period_ns` / `control_period_ns`；Runtime 按固定周期间隔（仿真时间整数纳秒）以缓存传感器/允许定位数据构建无帧 bundle 调用选择加入的算法；`request_emergency_task()` 下一步触发一次 emergency task；`AlgorithmSlot` 转发 capability。
- Workbench CLI：`--multirate=on|off --decision-ms=F --control-ms=F`；状态 JSON/Manifest 导出周期与任务计数。C ABI v1/v2 结构不变。

### 5. 编码器基准、实验身份、回放索引与录制预算（FRS-31、FRS-33、FRS-34、FRS-29 部分）
- `SensorSuite::reset(start_ns, initial_pose)` 支持显式初始真值位姿；Runtime 构造/Reset 在车辆复位后用初始快照建立编码器积分基准，避免遗漏首个物理周期位移。
- 新增 `core/sha256`（NIST 向量测试）；Manifest 升级为 `manifest_version=3`，`assets` 记录 scene/plugin/model/profile/runtime/QR 文件的 role、文件名、大小与 SHA-256；`model_id` 从模型 profile 读取；`run_config` 记录虚拟位姿变换/任务位姿来源/多速率配置；renderer 配置补充 localization 策略、初始虚拟位姿、虚拟任务位姿来源与观测源 capture_period/phase/mode。
- ReplayWorkspace 按 `(sim_time_ns, sequence)` 稳定排序建立回放事件索引，不再依赖导入日志的原始时间单调性。
- `ExperimentRecorder::record` 返回事件 sequence；WorkbenchController 按事件淘汰回收像素预算，并新增 `--record-frame-budget-mb` 可配置预算。

## 后果与已知限制

- Target execution-service 默认同步调用，与 `kAsynchronousWorker` 组合时目标任务不经过后台 worker；结果延迟仍可显式实验。
- Official 判罚位姿来源与双视角/复杂场景规则仍未确认：目前只提供可配置契约，不宣称官方语义；A11/A12 继续 BLOCKED。
- 多速率任务目前仅对重写 `accepts_task_kind()` 的进程内 C++ 算法生效；C ABI 插件仍只接收观察任务（保持 ABI 兼容）。
- 像素录制仍采用有界 JSON base64（已修复回收/可配置预算），尚未实现独立二进制帧文件存储与长时连续视觉回放；长时实验仍受事件环形缓冲与导出体积限制。
- 定位策略中的 `kInvalidDisplay` 只影响比赛显示/车载相机观测；开发者视图仍保留真值调试能力。

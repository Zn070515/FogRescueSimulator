# ADR-046: 端到端实验完整性与观测因果性冲刺（FRS-53–FRS-61 与 FRS-40/41 残余）

- **日期**：2026-12-16
- **状态**：Accepted（扩展 [ADR-028](028-target-timing-service-model.md)、[ADR-036](036-offline-resimulation-and-branch-execution.md)、[ADR-039](039-experimental-entity-behaviors.md)、[ADR-040](040-offline-resimulation-rerender.md)、[ADR-044](044-system-correctness-sprint.md)、[ADR-045](045-audit-fixes-sprint.md)）
- **关联**：`docs/04_TIME_AND_FIDELITY.md`、`docs/05_INTEGRATION.md`、`docs/06_WORKBENCH.md`、`docs/REVIEW_ARCHITECTURE.md`、`docs/DEVELOPER_PREVIEW.md`

## 背景

第二轮深度审核（`advices/ChatGPT.md`，锁定 `20de1ee4`）复查了 FRS-39–FRS-52 的落地情况，并指出新的确定缺陷、产品集成缺口与遗留项：

- **FRS-53（P1）**：固定输入重仿真在没有历史传感器快照时回填未来首条记录。
- **FRS-54（P1）**：传感器仅随视觉 observation 事件降采样记录，无法还原多速率设备交付与任务实际观测。
- **FRS-55（P1）**：闭环重仿真使用当前快照渲染过去捕获时刻，且捕获计划依赖旧实验成功交付的 observation 集合。
- **FRS-56（P1）**：正式 Renderer、显示刷新、曝光/拍屏光学、定位历史未接入闭环重仿真产品入口。
- **FRS-57（P1）**：异步帧入队即标记 `frame_pixels_recorded=true`，后台失败/淘汰回执未回传，日志可引用不存在的记录。
- **FRS-58（P1）**：`save_experiment_json()` 忽略 frame-store flush 失败，导出不完整实验时无显式完整性标记。
- **FRS-59（P2）**：权威 JSON/CSV 实验日志仍直接截断写入，未使用安全原子替换。
- **FRS-60（P2）**：异步任务 `start_time_ns` 仍使用提交时刻；未区分 Host monotonic / Simulation / Target 时间域；未分别统计计算超期与结果交付超期。
- **FRS-61（P2）**：定位恢复后 `Unknown -> Inside` 对可重复 EnterZone 规则是否触发未配置化。
- **FRS-40/41 残余**：重仿真 CLI 仍可能继承原算法资产哈希/模型身份；generation 内 Manifest 变更仍覆盖初始 Manifest。
- 审核同时要求将历轮问题抽象为可复用的测试/CI/workflow-lint 门禁。

## 决策

### 1. 时间因果性与 Observation Tape（FRS-53/54）
- 删除固定输入重仿真对 `observation_input_timeline.front()` 的未来回填；旧日志回放只允许使用不晚于任务时刻的快照，未来记录一律不使用。
- 为传感器/定位样本增加 Runtime 分配的 `sample_id`，新增独立 `observation_tape` 记录事件（IMU、编码器、各距离传感器、定位），在真实设备交付时记录（高频率不依附视觉帧）。
- `SimulationRuntime` 新增 `fixed_sensor_tape_provider` / `fixed_localization_tape_provider`；固定输入重仿真按时间轴回放录制交付状态，并由测量 ID 变化驱动 `sensor_triggered_algorithm`，不再用新车辆轨迹合成传感器/定位。
- `AlgorithmTimingRecord` 与工作台 `algorithm_timing` 日志记录 `imu_sample_id/encoder_sample_id/range_sample_ids/localization_sample_id`，可跨日志追溯每个任务实际使用的测量。
- 兼容性：无 tape 的旧日志走受控 fallback（仅过去快照，不合成新轨迹传感器，不未来回填）。

### 2. 闭环重仿真因果性与正式观测链（FRS-55/56）
- 核心 `ClosedLoopFrameProvider` 路径维护按时序的权威快照历史，provider 只收到 `snapshot_at_or_before(capture_time)`，禁止未来世界状态参与过去曝光。
- 闭环捕获计划优先来自 Manifest `renderer.observation_source` 的独立设备周期/相位/起始时刻，不再由旧实验成功交付的 observation 事件决定；缺失时才回退旧日志并记录 warning。
- 新增 `ClosedLoopStepProvider`（初始与每物理步以新权威快照驱动外部观测源）；`fogrescue_rerender --closed-loop` 使用正式 `WorldRenderer` + `RenderObservationSource` 重建显示刷新、拍屏曝光、屏幕捕获、场外定位历史与测量位姿显示策略，输出 `closed_loop_report` 字段与生成帧记录。
- `ResimulationPlan`/CLI/工具支持 `--closed-loop`，core-only `fogrescue_resim` 仍明确拒绝无观测生成器的闭环模式。

### 3. 异步持久化回执与导出完整性（FRS-57/58）
- `ExperimentFrameStore` 新增 `FrameStoreStoreStatus::kQueued`（异步 enqueue）与 `FrameStoreRecordState { Queued, Committed, DroppedBudget, DroppedIo, Evicted, DroppedQueue }`；新增 `receipt(record_index)` / `receipts()` 后台完成回执；预算淘汰逐条标记 `kEvicted`；`frames_stored` 只统计已提交，新增 `frames_queued`。
- 工作台 observation 事件在入队时记录 `frame_store_state=queued`、`frame_pixels_recorded=false`；最终导出/保存时 `sync_frame_store_receipts()` 排空后台队列并依据回执更新每条 observation 的最终状态、CRC、stored_bytes、`frame_pixels_recorded` 与遗漏原因。
- 实验 JSON 顶层新增 `integrity`：`flush_ok`、`committed_frames`、`failed_frames`、`evicted_frames`、`missing_record_indices`、`evicted_record_indices`、`failed_record_indices`、`dropped_events`、`resimulation_capable`。导出不再忽略 flush 失败，而是允许保留部分证据并显式标记不完整。

### 4. 权威文件原子替换（FRS-59）
- `ExperimentRecorder::save_json()` / `save_csv()` 与 `WorkbenchSession` 侧车复制改用临时文件 + `replace_file_safely()`；`replace_file_safely` 拒绝替换目录目标，失败保留原文件并清理临时文件。
- 帧存储、视频导出、JSON/CSV 日志共用同一原子替换原语。

### 5. 时间域分离与交付超期（FRS-60）
- `AlgorithmTimingRecord` 增加 `enqueue_time_ns`、`host_execution_start_ns/end_ns`、`delivery_deadline_missed`；`start_time_ns` 对异步 Worker 使用实际开始时的仿真时钟（原子读取当前仿真时间），不再复用入队/交付时间。
- `AlgorithmTaskStats` 新增 `delivery_deadline_missed`，区分计算/目标服务超期与最终物理步应用晚于 deadline 的控制交付超期；工作台日志与遥测导出全部字段。

### 6. 可配置区域恢复语义（FRS-61）
- Mission 区域规则状态改为基础 Known/Unknown 跟踪；无效定位期间进入 Unknown；恢复后 `Unknown -> Inside` 默认 `suppress`（不把观测恢复伪造为新进入），规则可通过 JSON `on_recovery: "suppress"|"trigger"` 配置；Manifest/重仿真同步保留 `on_recovery`。官方规则未确认，默认保守。

### 7. 重仿真资产身份与不可变代际 Manifest（FRS-40/41 残余）
- `run_resimulation` 新增显式 `ResimulationAlgorithmIdentity { algorithm_id, algorithm_version, model_id, algorithm_config_json, assets }` 重载；替换算法时剥离原算法/模型资产并按实际 Plugin/Model/Profile/RuntimeLibrary 重新计算 SHA-256，记录 `parent_experiment` 与 `parent_generation`。`fogrescue_resim`/`fogrescue_rerender` CLI 构造显式身份描述符，模型标签使用当前实际 profile ID。
- `generation_manifests` 改为不可变代际初始 Manifest；`update_metadata()` 不再覆盖已有代际初始 Manifest，而是在 `manifest_epoch` 事件记录完整 metadata 快照与 epoch 编号。重仿真按目标代际初始 Manifest 重建配置，最终 metadata 与最新代际 Manifest/最新 epoch 一致性校验，且拒绝中途 identity/config epoch。

### 8. 审核问题抽象进 test / CI / workflow-lint
- 新增/扩展回归测试覆盖 FRS-39–FRS-61（含未来回填反例、Observation Tape 高频与多速率任务、闭环因果快照/独立捕获计划、异步提交回执/淘汰、导出完整性/原子日志、时间域分离、恢复语义、资产身份与代际 Manifest）。
- `tools/review/check_review_rules.py` 新增 **RA-015（category `ci`）**：校验 FRS-39–FRS-61 测试锚点存在，并静态守卫关键实现不变量（禁止未来回填模式、要求 tape/causal snapshot/receipt/atomic replace/manifest epoch/asset identity/time-domain/recovery guards）；`workflow-lint.yml` 的 `--category ci` 门禁与 CI baseline job 均自动执行，同步加入规则自测与 `docs/REVIEW_ARCHITECTURE.md`。

## 后果与已知限制

- Observation Tape 保存在实验事件日志中作为独立事件类型，而非单独二进制文件；日志事件上限仍由 `ExperimentRecorderConfig` 控制，达到上限时 `dropped_events` 会使完整性摘要标记不可完整重仿真。
- `fogrescue_resim` CLI 仍仅固定输入模式；闭环正式观测链入口为 `fogrescue_rerender --closed-loop`（需 Renderer/OpenGL 构建）。
- 正式闭环入口沿用未标定光学/显示/传感器参数；A11/A12 保持 BLOCKED，官方比赛规则与失效判罚语义仍未冻结。
- `on_recovery` 默认 `suppress` 为保守实验默认，官方规则确认后需重新评估。

# ADR-038: C ABI v3 多速率任务类型契约（Decision/Control/Emergency）

- **日期**：2026-12-15
- **状态**：Accepted
- **关联**：`docs/05_INTEGRATION.md`、`docs/08_DELIVERY_AND_TESTS.md`、[ADR-006](006-algorithm-c-abi.md)、[ADR-007](007-dynamic-algorithm-loading.md)、[ADR-029](029-world-observation-fidelity-sprint3.md)、[ADR-033](033-system-semantics-sprint.md)

## 背景

FRS-28 已为进程内 C++ 算法加入 `AlgorithmTaskKind { kObservation, kDecision, kControl, kEmergency }` 与 `MultiRateScheduleConfig` 固定周期调度，但 C ABI 插件仍停留在 v2（仅 observation 语义），`CAlgorithmAdapter`/`DynamicAlgorithm` 未转发任务类型能力，外部比赛算法无法使用 50Hz 决策/400Hz 运控/紧急任务调度。需要向后兼容地开放该能力，同时保证 v1/v2 插件调用语义完全不变。

## 决策

### 1. C ABI v3 任务感知契约（header `fogrescue_algorithm.h`）
- 新增 `FOGRE_ALGORITHM_ABI_VERSION_V3 = 3`、入口 `fogre_algorithm_get_ops_v3`、任务枚举 `fogre_task_kind_t`（`FOGRE_TASK_OBSERVATION=1`、`DECISION=2`、`CONTROL=3`、`EMERGENCY=4`，与核心 `AlgorithmTaskKind` 值通过 `static_assert` 锁定）以及位掩码常量 `FOGRE_TASK_KIND_BIT_*` / `FOGRE_TASK_KIND_BIT_ALL`。
- `fogre_observation_view_v3_t` 在 v2 相同字段顺序（session_generation/has_frame/frame/IMU/encoder/range_sensors）之后追加 `task_kind` 与 `reserved=0`；`fogre_algorithm_ops_v3_t` 在 `abi_version`/`user_data` 之后追加 `accepted_task_kinds` 与 `reserved=0`，再给出 `on_init/on_step/on_reset/on_shutdown`。
- 严格校验（`CAlgorithmAdapter` v3 构造）：`struct_size`/`abi_version` 匹配，`on_init`/`on_step` 非空，`reserved == 0`，`accepted_task_kinds` 不得含未知位且**必须包含 OBSERVATION**；否则抛 `std::invalid_argument` 使加载失败。OBSERVATION 必含保证相机/传感器触发的传统观察语义不变；DECISION/CONTROL/EMERGENCY 为显式 opt-in。
- 宿主加载优先级：`DynamicAlgorithm` 依次探测 `fogre_algorithm_get_ops_v3` → `v2` → `v1`；v3 载荷下 `DynamicAlgorithm::accepts_task_kind()` 加锁转发适配器位掩码；v1/v2 仍只接受 `kObservation`。v3 的 decision/control/emergency 调用沿 `ObservationBundle.task_kind` 翻译为 v3 `task_kind`，可由 Runtime 无相机帧传感器 bundle 触发；帧/传感器字段与 v2 相同。
- `CAlgorithmAdapter` 共用模板化观察字段填充（frame/IMU/encoder/range）以避免 v2/v3 字段漂移；debug sink/命令/异常隔离/生命周期回调行为与 v1/v2 一致。调试输出在无帧任务时仍以 `session_generation` 绑定、`source_frame_id=0`。

### 2. 示例与测试
- 新增 `examples/algorithms/multirate_task_controller.c`（C ABI v3 示例，接受全部任务位）：OBSERVATION 只报告帧/计数不发命令；DECISION 由距离/编码器计算目标速度与转向；CONTROL 以 IMU 偏航率阻尼输出命令；EMERGENCY 输出零速度/零转向；全部为未标定占位参数。默认构建并安装到 Developer Preview `bin/`。
- 新增 `tests/plugins/test_plugin_v3.c` 测试插件（仅导出 v3，接受全任务位，按 task kind 返回不同命令并输出 `task=<k>` 调试文本）。
- 测试覆盖：
  - `core.c_header_c`：v3 结构字段顺序、枚举/位掩码数值、C 编译可用性。
  - `core.c_algorithm_adapter`：v3 构造校验（坏版本/大小/回调/缺 OBSERVATION/未知位/reserved 非零）、掩码 `accepts_task_kind`、无帧 CONTROL 传感器 bundle 翻译、OBSERVATION 帧/调试源帧绑定、v1/v2 仍仅接受 OBSERVATION。
  - `core.dynamic_algorithm`：v3 共享库加载优先、任务能力转发、Runtime + `MultiRateScheduleConfig` 实际触发 decision/control/emergency 任务并核对 DebugOutput/生效命令；v2 插件在相同配置下不会收到多速率任务（计数器为 0、无命令）。
  - `core.sdk_examples`：v3 示例插件能力/分任务行为/紧急停车验证。

### 3. 文档
- `docs/PLUGIN_CONTRACT.md` 升级为 v1/v2/v3 契约，明确掩码/保留字段/优先级/兼容性；`docs/DEVELOPER_PREVIEW.md`、`README.md`、`examples/README.md` 更新示例与限制说明。

## 后果与已知限制

- v1/v2 头文件结构与入口符号不变，旧插件无需重新编译；旧插件仍只接收 observation 任务，不因多速率配置被意外调用。
- v3 仍不包含场外定位传输（需官方规则确认）、长度化字符串、沙箱或崩溃隔离；插件崩溃仍终止宿主进程。
- 多速率任务的周期与调度语义仍为工程实验默认（50Hz/400Hz 可配置），不宣称官方芯片/规则时序；传感器真实性与标定仍为未完成项（A11/A12 BLOCKED）。
- v3 插件只声明自己接受的 task kinds；未声明 kinds 不会被调用（Runtime 计数与命令保持为 0），调度本身不会伪装成已执行。

# ADR-028: 目标芯片算法服务时序模型（Target Timing 队列）（默认语义已由 ADR-033 调整）

- **日期**：2026-12-15
- **状态**：Accepted（实验/未标定模型）
- **关联**：`docs/05_INTEGRATION.md`、[ADR-010](010-async-algorithm-worker.md)、[ADR-027](027-loongarch-cross-build-and-behavior-probe.md)

## 背景

`docs/05_INTEGRATION.md` 的「时序与 HIL」要求区分 PC native 实际耗时与 target timing：真实计算结果按实验目标时间交付，体现串行服务容量与 latest-wins 队列；若宿主计算能力不足不得提前交付；确定性模式可阻塞墙钟而不泄露未来世界信息，实时模式记录 miss；同时明确不得宣称仿真了真实龙芯微架构。此前 Runtime 仅有 PC 墙钟耗时记录与异步 worker latest-wins，target timing 队列未实现，且缺少可跨 LoongArch64/x86_64 验证的目标服务时序行为。

## 决策

### 1. `TargetTimingScheduler` 单服务台模型

新增 `include/fogrescue/core/target_timing.hpp` / `src/core/target_timing.cpp`：

- `TargetTimingConfig { enabled, service_time_ns, realtime }`，所有值均为实验/未标定工程假设；启用时 `service_time_ns` 必须 >0（否则抛 `std::invalid_argument`）。
- 一个串行服务台 + 单 pending 槽：
  - `submit(arrival_ns)` 在服务台空闲时立即开始，目标完成时间为 `arrival + service_time`；
  - 服务台忙碌时新结果进入单 pending 槽，**latest-wins**：更新结果替换之前 pending，返回 `replaced_pending` 与被丢弃的 `dropped_job_id`，并累计 `dropped_jobs()`（不抢占在途/当前服务台任务）；
  - `poll(now_ns)` 结算所有 `finish <= now_ns` 的完成项；当前任务完成后启动 pending，其目标开始时间为 `max(前任务完成时间, pending 到达时间)`，覆盖服务台空闲间隔；
  - 时间加法做有符号溢出检查（`std::overflow_error`）；`reset()` 清空当前/pending、job id 与丢弃计数。
- 调度器只计算实验目标时间线，不代表真实 LoongArch 微架构、CPU 周期或 2K0300 实测延迟。

### 2. Runtime 集成

- `RuntimeConfig` 新增可选 `target_timing`；启用时 Runtime 创建 `TargetTimingScheduler`。
- 算法结果（同步模式算法返回、异步 worker 完成结果）不再直接提交，而是通过 `handle_algorithm_result()` 在**真实结果已经产生之后**进入目标时间队列；因此结果永远不会在真实计算完成前/目标完成时间前交付。
- 每步 `step_physics()` 在收集/处理当前步观测与异步结果后执行 `drain_target_timing(now_ns)`：结算到期目标结果并以现有 `apply_algorithm_result` 路径提交 DebugOutput/命令/错误；随后再进行 `command_channel_->collect_effective(now)`。`collection` 仍受既有指令延迟/噪声/会话代际隔离约束。
- latest-wins 被替换的 pending 结果从待应用表移除，不提交命令/DebugOutput，也不生成应用时序记录；`target_timing_dropped_jobs()` 暴露丢弃计数。
- `AlgorithmTimingRecord` 增加可选 `target_start_time_ns`、`target_completion_time_ns`、`target_service_time_ns` 与 `target_deadline_missed`；仅在 target timing 启用时填充。`realtime=true` 时，PC 墙钟执行耗时大于 `service_time_ns` 记为 deadline miss，但不会提前交付；确定模式下 PC 耗时不影响目标时间线。
- Reset 清空 pending 结果、重置调度器并清零丢弃计数。

### 3. Workbench / 验证

- CLI 新增 `--target-service-ms=<ms>` 与 `--target-realtime`（后者要求正值 service time）。
- 状态导出/遥测新增 `target_timing_enabled`、`target_timing_dropped_jobs`、`last_target_service_time_ns`、`last_target_completion_time_ns`、`last_target_deadline_missed`；实验日志 `algorithm_timing` 事件记录目标开始/完成/服务时间与 miss 标记；遥测面板显示 target 行。
- `verify_workbench_gui.py` 新增 `--expect-target-service-ms`，校验启用与配置值；目标时序下最新观测尚未得到结果时允许最新 DebugOutput 处于 pending（target timing 故意延迟），不回退成伪造匹配。
- 行为探针新增 `target_timing` 调度序列输出；`test_target_timing` 覆盖调度器串行/空闲间隔/latest-wins/重置/非法配置/溢出，以及 Runtime 延迟交付、pending 替换、命令仅在目标完成步生效、Reset 隔离、realtime miss 记录。

## 后果与限制

- 现在可配置实验目标服务时间，观察算法结果在模拟时间上按串行服务容量与 latest-wins 队列交付，并区分 PC 墙钟耗时与目标服务时间；确定模式下目标时间线可复现且不提前暴露结果，实时模式记录宿主较慢的 deadline miss。
- 该模型不是实测龙芯性能模型：`service_time_ns` 需在真实 2K0300/2K0301 板卡上测量/标定后才能作为有依据的目标参数；当前不做指令级/缓存/内存带宽/外设中断建模，也不改变物理世界因果顺序或任务规则。
- target timing 的结果入队时间为 PC 真实结果可用时刻；它模拟目标服务台吞吐/延迟，而不是把 PC 计算映射为龙芯执行周期；异步 worker 的 latest-wins 与目标队列 latest-wins 独立存在，可能产生丢弃计数语义差（见测试/报告）。
- 不提供抢占、优先级、硬实时超时中断或 HIL 协议；这些留待后续。

# ADR-010: 异步算法 Worker 模式与耗时记录

- **日期**：2026-12-14
- **状态**：Accepted
- **关联**：`docs/04_TIME_AND_FIDELITY.md`（暂停隔离、session generation、实际耗时/模拟耗时区分）、`docs/05_INTEGRATION.md`（Runtime 取消/重置/超时策略）、[ADR-005](005-algorithm-isolation-and-sync-mode.md)

## 背景

ADR-005 明确了确定性同步执行模式的边界，并指出异步 worker 与 target timing 需后续单独设计。实际代码审查也指出：同步调用算法会阻塞仿真推进，且需要区分本机真实计算耗时与仿真/目标平台时间。CARLA 等仿真器的实践同样区分同步固定步长与真实时间/异步模式，并强调帧时间戳与数据对齐。

## 决策

1. **两种执行模式**：`RuntimeConfig::algorithm_mode`
   - `kDeterministicSynchronous`（默认）：保持原有行为，在 `step_physics()` 内同步调用算法，结果立即可用，用于可重复实验。
   - `kAsynchronousWorker`：运行时启动后台 worker 线程，所有 `on_step` 调用都在该线程串行执行；主线程 `step_physics()` 在提交观察与轮询结果时不等待算法完成，仿真可继续推进。
2. **有界 latest-wins 队列**：worker 维护单槽 pending 队列；当 worker 忙碌且有更新的观察到达时，旧 pending 观察被替换并计入 `dropped_algorithm_jobs()`。worker 一次仅处理一个观察，避免并发调用算法内部状态。完成结果进入完成队列，由主线程在后续 `step_physics()` 中取走并应用。
3. **生命周期与线程安全**：
   - `on_init` 在启动 worker 前调用；`on_shutdown` 在停止并 join worker 后调用；
   - `reset()` 先丢弃 pending、等待在途 `on_step` 完成（`join`/条件变量同步），再调用 `on_reset()`，清除完成结果与日志，然后重置会话/RNG/管线；旧代结果不会应用到新会话；
   - 暂停期间 `step_physics()` 不推进且不应用结果，完成结果保留到恢复后的步进；`pause()` 不强制中断正在执行的算法。
4. **耗时记录**：两种模式均在 `apply_algorithm_result` 记录 `AlgorithmTimingRecord`（`frame_id`、generation、观察交付时间、结果应用时间、PC wall-clock 执行耗时、是否应用），通过 `algorithm_timings()` 暴露；异步模式墙钟耗时在 worker 线程用 `std::chrono::steady_clock` 测量，与仿真时间分离。过期 generation 结果被丢弃并计入 `stale_algorithm_results()`。
5. **同步接口保留**：算法 C ABI / `IAlgorithm` 观测隔离不变；`IAlgorithm` 对象生命周期仍需长于运行时。

## 已知不足与后续

- 尚未实现硬超时/抢占（算法阻塞时 `reset`/析构会等待在途调用结束）；超时策略与 target timing 交付队列需后续扩展。
- 异步模式结果应用时间取决于主线程轮询与墙钟调度，不具备逐位确定性；可重复实验应使用默认同步模式。
- 目前仅单 worker、单输入串行；多 worker/并行通道与 latest-wins 完成结果丢弃策略尚未实现；未对 GPU 异步推理流做专门处理。
- 未运行 ThreadSanitizer；并发正确性当前依靠互斥锁/条件变量设计、单元测试与 ASan/UBSan 验证。

## 测试

`tests/test_runtime_async.cpp`（`core.runtime_async`）覆盖：主线程在算法阻塞时继续推进仿真；latest-wins 替换 pending 观察并计数；完成结果按顺序应用与指令生成；wall-clock 计时与观察/应用时间记录；暂停期间结果隔离；运行中 `reset()` 等待在途调用并丢弃旧结果、新 generation 继续运行。

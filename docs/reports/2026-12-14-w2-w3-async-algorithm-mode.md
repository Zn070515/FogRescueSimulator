# 2026-12-14 W2/W3 异步算法 Worker 模式验证报告

关联：`docs/04_TIME_AND_FIDELITY.md`、`docs/05_INTEGRATION.md`、[ADR-005](../adr/005-algorithm-isolation-and-sync-mode.md)、[ADR-010](../adr/010-async-algorithm-worker.md)

## 1. 新增内容

| 模块 | 文件 | 能力 |
|---|---|---|
| 异步执行模式 | `include/fogrescue/core/runtime.hpp`、`src/core/runtime.cpp` | `AlgorithmExecutionMode::{kDeterministicSynchronous, kAsynchronousWorker}`；后台 worker 线程串行执行 `IAlgorithm::on_step`；主线程 `step_physics()` 继续推进仿真并轮询结果 |
| latest-wins pending 队列 | 同上 | 单槽 pending 队列，worker 忙碌时新观察替换旧 pending，`dropped_algorithm_jobs()` 计数；完成结果由主线程步进时取走并应用 |
| 生命周期/线程安全 | 同上 | 构造时 `on_init` 后启动 worker；析构先停止并 join 再 `on_shutdown`；`reset()` 先丢弃 pending、等待在途调用完成，再 `on_reset`、清空完成结果/日志、重置会话与 RNG；暂停期间完成结果保留到恢复步进 |
| 耗时记录 | 同上 | 两种模式均记录 `AlgorithmTimingRecord`：`frame_id`、generation、观察交付时间、应用时间、PC wall-clock 耗时与是否应用；提供 `algorithm_timings()`、`stale_algorithm_results()`、`dropped_algorithm_jobs()`、`algorithm_mode()` |
| 线程支持 | `src/core/CMakeLists.txt` | `find_package(Threads REQUIRED)` 并公开链接 `Threads::Threads`（Windows 与 Linux/WSL 构建） |

## 2. 新增测试

| CTest 名称 | 测试文件 | 覆盖验收点 |
|---|---|---|
| `core.runtime_async` | `tests/test_runtime_async.cpp` | 算法阻塞时主线程仿真时间继续推进且不产生结果；latest-wins 替换 pending 观察并计数（帧 1/3 处理、帧 2 被丢弃）；完成结果应用到指令溯源与 DebugOutput；`AlgorithmTimingRecord` 的 frame_id/观察时间/应用标志；暂停期间结果隔离、恢复后应用；`reset()` 与在途 worker 同步等待、丢弃旧 generation 结果、清空日志后新 generation 继续运行；析构时 worker 停止且 `on_shutdown` 调用一次 |

## 3. 执行结果

- Windows MSVC Debug（配置本地 ONNX Runtime 1.32.0，warnings-as-errors）：`pwsh -NoProfile -File tools/build.ps1` → **21/21 tests passed**。
- WSL Linux GCC Sanitizer（`linux-gcc-sanitize`，ASan+UBSan+LSan，warnings-as-errors）：**19 passed，2 skipped**（两个 ONNX 推理测试因无运行环境跳过）。
- `uv run python tools/lint_cpp.py` 通过（允许激进写法但需显式处理说明的策略）。
- `clang-format` 检查通过。

## 4. 已知不足与未完成项

- 尚未实现硬超时/抢占；算法内部长期阻塞时 `reset()`/析构会等待在途调用完成。
- 异步结果应用时机依赖主线程步进与墙钟调度，非逐位确定；可重复实验应使用默认同步模式。
- 仅单 worker 单串行通道；多 worker/并行通道、完成结果丢帧策略、GPU 流异步与 target timing 可配置交付尚未实现。
- 未运行 ThreadSanitizer；并发正确性依靠互斥锁/条件变量设计、单元测试与 ASan/UBSan 验证。

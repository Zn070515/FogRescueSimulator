# 2026-12-14 W2/W3 运行时闭环验证报告

关联：`docs/04_TIME_AND_FIDELITY.md`（端到端链路与时间语义）、`docs/05_INTEGRATION.md`（AlgorithmLifecycle 草案）、`docs/08_DELIVERY_AND_TESTS.md`（W2/W3、A03/A04/A07/A09/A10）

## 1. 新增模块

| 模块 | 文件 | 能力 |
|---|---|---|
| 算法生命周期接口 | `include/fogrescue/core/runtime.hpp` | `IAlgorithm`：`on_init()`（不接收场景定义或世界真值）、`on_step(observation, sim_time)`、`on_reset()`、`on_shutdown()`；返回 `AlgorithmStatus`、可选 `AlgorithmCommandIntent`（速度 + 显式 `SteeringKind` + 转向值）与 `DebugOutput` |
| 运行时闭环 | `include/fogrescue/core/runtime.hpp`、`src/core/runtime.cpp` | `SimulationRuntime` 组合 `SimulationSession`（时钟/快照/RNG/场景）、`ObservationPipeline`（图像延迟/抖动）与 `CommandChannel`（控制延迟/抖动/高斯噪声）。`step_physics()` 顺序：推进固定物理步 → 交付到期观察帧 → 调用算法 → 提交指令意图 → 收集到期生效指令并记录完整溯源 (`AppliedCommand`) |
| generation 与复位 | 同上 | `reset()` 调用算法 `on_reset()`、递增 session generation、重置时钟/调度器/RNG 并重建 I/O 管线与队列，清空观察/调试/指令日志与计数；旧 generation 帧提交被拒绝 |
| 异常隔离 | 同上 | 算法 init/step/reset 抛出的 `std::exception`/未知异常均被运行时捕获并记录错误计数与 `last_error()`，不跨运行时边界传播；异常不阻断后续步 |
| 生命周期 | 同上 | 构造时 `on_init()`；析构时 `on_shutdown()`（异常被吞掉以保证析构安全）；运行时内部要求非空场景以维护世界快照，但不向算法暴露场景对象 |

## 2. 新增测试

| CTest 名称 | 测试文件 | 覆盖验收点 |
|---|---|---|
| `core.runtime` | `tests/test_runtime.cpp` | W2/W3/A03/A04/A07/A09/A10 支撑：场景非空校验；init 失败/异常健康状态；40 ms 观察延迟 + 20 ms 指令延迟下帧→算法→指令→生效完整时序与字段；延迟期间不提前调用算法/生效；调试输出与源帧绑定；零噪声恒等；带噪声距离/转角溯源与 `effective = original + delta`；`reset()` 清除队列/日志/计数、旧 generation 帧拒绝、同种子噪声序列复现；算法 step 异常被捕获且后续步可继续；暂停/恢复与 `advance_to` |

## 3. 执行结果

- Windows MSVC Debug：`pwsh -NoProfile -File tools/build.ps1` → **13/13 tests passed**。
- WSL Linux GCC Debug：`pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-debug` → **13/13 tests passed**。
- `clang-format --dry-run --Werror` 通过。

## 4. 已知不足与未完成项

- `IAlgorithm` 目前为进程内 C++ 虚接口，且在 `step_physics()` 内同步执行（确定性同步实验模式，复杂算法会阻塞仿真步进）；尚未实现稳定 C ABI、动态库加载/热重载、独立 worker 进程隔离、目标时序交付与超时/看门狗策略（见 ADR-005）。
- 尚未实现真实比赛视觉算法接入、实际算法耗时模拟（target timing vs wall timing）、C/C++ 外部工程构建/重载流程（A07 完整验收）与 ONNX Runtime/NCNN 真实模型推理（W5/A08）。
- 运行时按固定物理步推进并轮询到期队列，尚未与 `EventScheduler` 的子步事件调度整合；相机/决策周期排程需由上层驱动提交帧或后续 runtime scheduler 扩展。
- 指令通道满/旧 generation 提交失败仅由底层计数拒绝，runtime 尚未把这类失败的拒绝原因、队列深度/丢弃统计暴露到日志/UI；实验记录/回放导出（A13）尚未实现。
- 车辆运动模型、真实闭环（A11/A12）仍为 BLOCKED/未标定，运行时只记录指令不推进车辆物理。

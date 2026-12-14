# ADR-006: 算法 C ABI v1 与进程内适配层

- **日期**：2026-12-14
- **状态**：Accepted
- **关联**：`docs/05_INTEGRATION.md`（算法接口、C ABI 边界）、`docs/08_DELIVERY_AND_TESTS.md`（W3/A07）、[ADR-005](005-algorithm-isolation-and-sync-mode.md)

## 背景

比赛核心代码使用 C 句柄式约定，仿真器内部使用 C++。为了让外部 C/C++ 算法在不依赖渲染库、工作台与 C++ ABI 细节的前提下接入仿真运行时，需要提供稳定的 C ABI 边界。当前阶段优先覆盖进程内回调接入，动态库加载、热重载与异步 worker 另行设计。

## 决策

1. 新增纯 C 头文件 `include/fogrescue/c_api/fogrescue_algorithm.h`（ABI 版本 1）：
   - 固定宽度字段的 `fogre_frame_view_t`（schema 版本、frame_id、generation、采集/交付时间、来源、像素格式、宽高/通道/stride、只读像素指针与字节数）；
   - `fogre_observation_view_t`（session generation + 可选帧视图；无帧时 `has_frame=0`）；
   - `fogre_command_t`（`has_command`、速度、显式 `fogre_steering_kind_t`、转向值）；
   - `fogre_debug_sink_t`（`emit_text` / `emit_detection` 回调，数据在回调期间被适配器复制）；
   - `fogre_algorithm_ops_t`（`struct_size`、`abi_version`、`user_data`、`on_init`、`on_step`、可选 `on_reset`/`on_shutdown`）。
2. 算法回调只接收合规观测与仿真时间，**不接收场景定义或世界真值**；指针仅在当次回调期间有效。未知转向类型、空必需回调、版本/结构大小不匹配均被拒绝或转换为 `FOGRE_ALG_ERROR`。
3. 新增 C++ 适配器 `fogrescue::core::CAlgorithmAdapter`（`include/fogrescue/core/c_algorithm_adapter.hpp`）实现 `IAlgorithm`：负责观测视图转换、命令/转向类型映射、DebugOutput 收集、回调异常隔离与可选生命周期回调调用；验证核心枚举与 C ABI 常量一致（`static_assert`）。
4. 当前只支持进程内函数指针表接入；不实现动态库 `LoadLibrary`/`dlopen`、插件热重载、独立进程隔离与异步 worker（后续 ADR）。

## 后果与限制

- 外部 C 算法可用纯 C 头文件编译并通过 `CAlgorithmAdapter` 注入 `SimulationRuntime`；`tests/test_c_header.c` 验证头文件可从 C 编译。
- `struct_size` 当前要求与 `sizeof(fogre_algorithm_ops_t)` 精确一致；版本变更需提升 `abi_version` 并同步更新适配器与测试。
- C 回调抛出的异常由适配器捕获并转为错误结果/调试文本，不跨边界传播；`on_reset`/`on_shutdown` 异常被吞掉以保证生命周期安全。
- 帧缓冲指针只在 `on_step` 调用期间有效；算法若需要异步使用必须自行复制像素。动态库加载/热重载与 A08 模型推理后端仍待后续实现。

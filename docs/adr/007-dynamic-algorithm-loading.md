# ADR-007: 外部算法动态库加载与热重载

- **日期**：2026-12-14
- **状态**：Accepted
- **关联**：`docs/05_INTEGRATION.md`（算法接口、热重载与运行时）、`docs/08_DELIVERY_AND_TESTS.md`（W3/A07）、[ADR-005](005-algorithm-isolation-and-sync-mode.md)、[ADR-006](006-algorithm-c-abi.md)

## 背景

ADR-006 实现了进程内 C ABI 回调接入，但外部算法仍需以静态链接或进程内回调方式编译进宿主。W3/A07 要求真实视觉代码可独立构建、加载与重载，且失败时保持安全状态。需要提供跨平台（Windows `LoadLibraryW`/`GetProcAddress`，Linux `dlopen`/`dlsym`）的动态库加载与原子热重载基础能力。

## 决策

1. **插件入口约定**：C ABI 头文件增加导出宏 `FOGRE_ALGORITHM_API`、入口符号名 `FOGRE_ALGORITHM_ENTRY_NAME`（`fogre_algorithm_get_ops_v1`）与函数签名 `fogre_status_t fogre_algorithm_get_ops_v1(fogre_algorithm_ops_t* out_ops)`。插件填充 `struct_size`、`abi_version`、`user_data` 与回调表并返回 `FOGRE_ALG_OK`。
2. **加载器与适配**：新增 `fogrescue::core::DynamicAlgorithm`（`include/fogrescue/core/dynamic_algorithm.hpp`）实现 `IAlgorithm`，内部持有动态库句柄与 `CAlgorithmAdapter`：
   - 构造时加载动态库、解析入口符号、调用入口获取 ops，并校验 ABI/结构/必需回调；失败抛出 `std::runtime_error`。
   - 生命周期委托给插件回调；析构时若已初始化且未关闭，先调用 `on_shutdown`，再销毁适配器并卸载动态库。
   - 插件仅通过 C ABI 观测视图/命令/调试 sink 与运行时交互，不接收场景真值（延续 ADR-005/006）。
3. **热重载语义**：`reload(new_library_path)` 先加载并校验新库，若当前已初始化则先调用新插件的 `on_init()`；全部成功后才关闭旧插件、释放旧适配器与旧库并切换。任一阶段失败（路径不存在、缺少入口、ABI 不兼容、初始化失败）返回 `false`，旧插件保持有效。调用方应在运行时暂停/空闲（无并发步进）时执行重载。
4. **当前限制**：仍为同进程加载，不提供独立 worker 隔离、沙箱、超时/看门狗或跨编译器 ABI 稳定性保证；Windows 上同路径文件可能被已加载模块锁定，热重载通常需要新文件路径/构建产物再切换。

## 后果与验证

- 外部算法可编译为独立共享库（Windows `.dll` / Linux `.so`），通过 `DynamicAlgorithm` 注入 `SimulationRuntime`，无需修改仿真器核心代码。
- 测试使用 CMake 构建的纯 C 测试插件（A/B 两个变体、错误 ABI 插件、缺少入口插件）覆盖 Windows 与 Linux：加载失败处理、独立生命周期、运行时端到端指令/调试输出、暂停期间 A→B 热重载、失败重载保留旧插件；结果见 `docs/reports/2026-12-14-w3-dynamic-algorithm.md`。
- 动态库导出仅在 Windows 使用 `__declspec(dllexport)` / Linux 使用 default visibility；插件文件未纳入版本控制，由构建生成。
- 后续需要模型推理后端（W5/A08）或独立进程算法 worker 时，另行设计并记录 ADR。

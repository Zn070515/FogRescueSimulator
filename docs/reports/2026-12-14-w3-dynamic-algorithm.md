# 2026-12-14 W3 外部算法动态库加载与热重载验证报告

关联：`docs/05_INTEGRATION.md`、`docs/08_DELIVERY_AND_TESTS.md`（W3/A07）、[ADR-005](../adr/005-algorithm-isolation-and-sync-mode.md)、[ADR-006](../adr/006-algorithm-c-abi.md)、[ADR-007](../adr/007-dynamic-algorithm-loading.md)

## 1. 新增内容

| 模块 | 文件 | 能力 |
|---|---|---|
| 插件入口与导出宏 | `include/fogrescue/c_api/fogrescue_algorithm.h` | `FOGRE_ALGORITHM_API` 导出宏、入口符号常量 `FOGRE_ALGORITHM_ENTRY_NAME`（`fogre_algorithm_get_ops_v1`）与入口函数签名 `fogre_algorithm_get_ops_v1_fn` |
| 动态算法加载器 | `include/fogrescue/core/dynamic_algorithm.hpp`、`src/core/dynamic_algorithm.cpp` | `DynamicAlgorithm` 实现 `IAlgorithm`：Windows `LoadLibraryW`/`GetProcAddress` 与 Linux `dlopen`/`dlsym` 加载插件、解析入口、通过 `CAlgorithmAdapter` 校验 ABI/回调；生命周期委托；析构时安全关闭并卸载；`reload(new_path)` 先加载/初始化候选插件，成功后切换并关闭旧插件，失败保留旧插件 |
| 测试插件 | `tests/plugins/test_plugin_algorithm.c`、`test_plugin_bad_abi.c`、`test_plugin_noentry.c` | 纯 C 测试插件：变体 A（速度 0.4、前轮转角）、变体 B（速度 0.8、角速度），经调试 sink 输出带插件标识/步数/generation/仿真时间的文字；错误 ABI 版本插件；缺少入口符号插件 |

## 2. 新增测试

| CTest 名称 | 测试文件 | 覆盖验收点 |
|---|---|---|
| `core.dynamic_algorithm` | `tests/test_dynamic_algorithm.cpp` | 不存在/缺少入口/ABI 错误动态库加载失败拒绝；独立生命周期与 `reload` 成功切换（A→B）；失败 `reload` 保留旧插件；重复 `on_shutdown` 幂等；与 `SimulationRuntime` 端到端集成（插件 A 帧→指令 0.4 前轮；暂停期间热重载到 B；后续帧→指令 0.8 角速度；失败重载后仍为 B；调试文本含插件标识与步数）；运行时析构后插件关闭/卸载正常 |

## 3. 执行结果

- Windows MSVC Debug：`pwsh -NoProfile -File tools/build.ps1` → **17/17 tests passed**。
- WSL Linux GCC Debug：`pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-debug` → **17/17 tests passed**。
- `clang-format --dry-run --Werror` 通过。

## 4. 已知不足与未完成项

- 同进程动态库加载，不是独立 worker/沙箱；插件崩溃仍可能影响宿主进程，尚无线程/进程隔离与超时/看门狗。
- 热重载要求调用方在运行时暂停/空闲时调用；当前同步执行模式下无并发步进，但未来异步模式需增加等待/代际校验。
- Windows 上同一路径的已加载 DLL 可能被文件锁占用，热重载通常需要新文件路径或先复制新版本；未实现原地替换。
- 尚未定义跨编译器/跨平台二进制 ABI 稳定性保证与插件版本兼容矩阵；插件未做签名/来源校验。
- 正式比赛视觉算法、模型推理后端（W5/A08）、图形化工作台（W4）与车辆运动闭环（W6/A11/A12）仍未完成。

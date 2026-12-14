# 2026-12-14 W3 算法 C ABI 适配层验证报告

关联：`docs/05_INTEGRATION.md`、`docs/08_DELIVERY_AND_TESTS.md`（W3/A07）、[ADR-005](../adr/005-algorithm-isolation-and-sync-mode.md)、[ADR-006](../adr/006-algorithm-c-abi.md)

## 1. 新增模块

| 模块 | 文件 | 能力 |
|---|---|---|
| 算法 C ABI v1 | `include/fogrescue/c_api/fogrescue_algorithm.h` | 纯 C 头文件（可被 C 编译器直接包含）：ABI 版本与结构大小、像素格式/观测来源/转向类型枚举、只读帧视图、观测视图、命令结构、调试输出 sink、算法回调表（`on_init`、`on_step`、可选 `on_reset`/`on_shutdown`）；不暴露场景定义或世界真值 |
| C++ 适配器 | `include/fogrescue/core/c_algorithm_adapter.hpp`、`src/core/c_algorithm_adapter.cpp` | `CAlgorithmAdapter` 实现 `IAlgorithm`：校验 ABI 版本/结构大小/必需回调；`ObservationBundle` → `fogre_observation_view_t`；命令/转向类型映射并拒绝未知类型；DebugOutput sink 收集文字与检测框；捕获回调异常；可选生命周期回调；`static_assert` 校验核心枚举与 C ABI 常量一致 |

## 2. 新增测试

| CTest 名称 | 测试文件 | 覆盖验收点 |
|---|---|---|
| `core.c_algorithm_adapter` | `tests/test_c_algorithm_adapter.cpp` | ABI 结构校验（空 ops、错误版本、错误 `struct_size`、缺 `on_init`/`on_step` 均拒绝）；C 回调接收帧视图字段（宽高/格式/来源/通道/stride/字节数/首像素/时间戳/generation/帧 ID）；命令与 DebugOutput（文字、检测框、源帧绑定）桥接；无帧 bundle；无命令输出；错误状态、非法转向类型、回调异常隔离；可选 reset/shutdown 回调；与 `SimulationRuntime` 端到端集成（提交帧→算法步→扰动通道→生效指令、reset 代际与关闭生命周期） |
| `core.c_header_c` | `tests/test_c_header.c` | 纯 C 编译/链接检查：公开 C ABI 头文件可在 C 编译器下使用，基础常量与结构大小检查 |

## 3. 执行结果

- Windows MSVC Debug：`pwsh -NoProfile -File tools/build.ps1` → **16/16 tests passed**。
- WSL Linux GCC Debug：`pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-debug` → **16/16 tests passed**。
- `clang-format --dry-run --Werror` 通过。

## 4. 已知不足与未完成项

- 仅支持进程内回调表接入；动态库加载/重载、独立 worker 进程隔离与超时策略尚未实现。
- 异步算法执行与 target timing 交付仍按 ADR-005 待后续独立设计；当前运行时为确定性同步执行模式。
- 帧缓冲指针只在 `on_step` 回调期间有效，异步使用需由算法自行复制；C ABI 跨编译器/跨平台二进制兼容性尚未验证。
- 尚未接入真实比赛视觉算法/模型推理后端（W5/A08）；真实车辆闭环（A11/A12）仍 BLOCKED/未标定。

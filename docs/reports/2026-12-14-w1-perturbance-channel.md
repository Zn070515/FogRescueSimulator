# 2026-12-14 W1 相关噪声与指令扰动通道验证报告

关联：`docs/04_TIME_AND_FIDELITY.md`（相关随机过程、指令通道）、`docs/05_INTEGRATION.md`（`ControlCommandDraft`）、`docs/08_DELIVERY_AND_TESTS.md`（A03/A04/A05/A10）

## 1. 新增模块

| 模块 | 文件 | 能力 |
|---|---|---|
| OU 相关噪声 | `include/fogrescue/core/ou_noise.hpp`、`src/core/ou_noise.cpp` | 一阶 Gauss-Markov 精确离散：`a = exp(-dt/tau)`，`n_next = a*n + sigma*sqrt(1-a²)*xi`；`sigma=0` 不消耗随机流；`dt=0` 返回当前值；参数校验 |
| 共享源相关高斯噪声 | 同上 | `CorrelatedGaussianSource`：显式协方差矩阵校验（方阵、对称、有限）与半正定 Cholesky 分解（支持奇异 PSD），固定随机流可复现 |
| 指令扰动通道 | `include/fogrescue/core/command_channel.hpp`、`src/core/command_channel.cpp` | 组合 `DelayQueue` + 命名随机流 + `CommandNoiseModel`：`ControlCommandDraft`（带 `SteeringKind` 类型标签）→ 延迟/非负均匀抖动 → 高斯噪声 → `AppliedCommand` 完整溯源字段（原指令、发出时间、目标生效时间、实际生效时间、噪声增量、生效指令） |
| 会话 generation 过滤 | 同上 | `submit(..., current_session_generation)` 拒绝旧会话命令（`kStaleGeneration`）；有界队列 `RejectNew` / `DropOldest` 与计数；`clear()` 用于 reset |

## 2. 新增测试

| CTest 名称 | 测试文件 | 覆盖验收点 |
|---|---|---|
| `core.ou_noise` | `tests/test_ou_noise.cpp` | A05：OU 稳态方差与 lag-1 自相关统计容差断言、`a=exp(-dt/tau)` 精确离散与半群一致、固定种子复现、协方差矩阵 PSD/对称/方阵校验、共享源样本协方差逼近目标矩阵 |
| `core.command_channel` | `tests/test_command_channel.cpp` | A03/A04/A10：40 ms 延迟精确生效且不早交付；抖动非负且有界、固定种子可复现、按目标生效时间排序；噪声仅对到期命令采样一次（中间空轮询不消耗随机流）；零噪声恒等；旧 generation 拒绝；溢出策略与 clear；完整原指令→延迟→噪声→生效指令溯源 |

## 3. 执行结果

- Windows MSVC Debug（`pwsh -NoProfile -File tools/build.ps1`）：8/8 tests passed。
- WSL Linux GCC Debug（`pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-debug`）：8/8 tests passed。
- `clang-format --dry-run --Werror`：通过。

## 4. 已知不足与未完成项

- 多轴 OU 共享噪声尚未与 `CorrelatedGaussianSource` 组合成多通道 OU 向量模型；当前相关源为独立的高斯共享源组件，可供后续坐标系/执行器扰动使用。
- `AppliedCommand` 暂无 CSV/JSON 导出与 UI 展示；A10 目前仅在核心数据结构与测试中可追溯。
- 指令限幅、零速/倒车语义与执行器映射仍待队内确认，未实现。
- W2（双世界、场景加载、观察视图与真实帧渲染 PoC）尚未开始。

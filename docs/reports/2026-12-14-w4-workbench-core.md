# 2026-12-14 W4 无头工作台核心、实验记录与回放验证报告

关联：`docs/06_WORKBENCH.md`、`docs/08_DELIVERY_AND_TESTS.md`（W4、A13）、[ADR-013](../adr/013-workbench-core-experiment-log.md)

## 1. 交付内容

| 模块 | 文件 | 说明 |
|---|---|---|
| 实验日志/重放 | `include/fogrescue/core/experiment_log.hpp`、`src/core/experiment_log.cpp` | 有界 `ExperimentRecorder`（JSON/CSV 导出与保存、丢弃计数）、严格校验的 `ExperimentLog` 加载、顺序重放 `ExperimentReplay`、base64 编解码 |
| 工作台控制 | `include/fogrescue/core/workbench.hpp`、`src/core/workbench.cpp` | `WorkbenchController`：运行/暂停/单步、advance_to、参数变更事件与回调、帧提交、reset、可见遥测、增量事件记录、帧像素有界缓存 |
| 运行时遥测 | `src/core/runtime.cpp`、`include/fogrescue/core/runtime.hpp` | 暴露观测管线/指令通道队列深度、拒绝、丢弃、旧代际计数 |
| 无头演示 | `poc/workbench_demo/workbench_demo.cpp`、`poc/workbench_demo/CMakeLists.txt` | 确定性合成测试帧（非渲染器替代）→ `DemoVisionAlgorithm` → 暂停/单步/继续 → 导出 `experiment.json` / `experiment.csv` |
| 测试 | `tests/test_workbench.cpp` | 记录/重放/base64/非法日志拒绝、暂停单步、遥测、参数变更、像素预算截断、JSON/CSV 落盘、确定性对比、reset/generation 隔离 |

## 2. 执行命令与结果

- Windows MSVC Debug（warnings-as-errors，本地配置 ORT 1.32.0 与 LiteRT 2.4.1）：
  - `ctest --preset windows-msvc-debug`：**23/23 tests passed**。
  - `core.workbench`：**PASS（164 checks）**，覆盖：
    - 暂停态 `run_step` 拒绝、`step_once` 推进 5 ms 且保持暂停、`advance_to` 暂停时返回 0；
    - 帧在 30 ms 提交、40 ms 交付、50 ms 生效；遥测显示帧年龄 20 ms、观测延迟 10 ms、排程滞后 0、算法墙钟耗时与模拟应用时间；
    - 参数 `gain` 从 1.0 改为 2.0 后下一生效指令原值速度从 0.5 变为 1.0，`parameter_change` 事件记录值与 applied；
    - 帧像素 36 bytes 仅首帧写入 base64（预算恰好 36），第二帧标记 `byte_budget` 省略，`frame_pixels_truncated=true`，首帧解码与原像素一致；
    - 导出 JSON 经 `load_experiment_log_from_json/file` 回读，元数据包含场景、算法、seed、执行模式、构建版本与确定性说明；CSV 表头与行数正确；
    - 相同 seed/帧的两次同步运行，非墙钟事件序列逐项一致；
    - `reset(1 ms)` 后 generation 2、计数清零、日志保留并追加 `session_reset`；旧 generation 帧被拒绝并记录 `stale_generation`；新 generation 帧指令序号从 1 重新开始。
- 无头演示：
  - 命令：`fogrescue_workbench_demo config/scenes/demo_fog_rescue.json build/workbench_demo_out`
  - 原始摘要：`sim_time_ns=395000000 generation=1 delivered_observations=10 submitted_commands=10 effective_commands=10 events=51 dropped_events=0`
  - 输出文件：`build/workbench_demo_out/experiment.json`、`experiment.csv`（本地构建产物，不提交）。
- WSL Linux GCC Sanitizer（`linux-gcc-sanitize`，ASan+UBSan+LSan + warnings-as-errors）：
  - **20 passed，3 skipped**（ONNX ×2、LiteRT ×1 因本地 Linux 缺运行库/模型跳过），无 sanitizer 报告。
- `tools/lint_cpp.py` / clang-format / `tools/check_docs.py` / `tools/verify_baseline.py`：在提交前运行并 PASS（见最终验证记录）。

## 3. 已知限制与未完成项

- 图形界面（世界视图/比赛显示视图/Inspector/时间线面板）与交互式参数控件尚未实现；当前交付为无头核心、遥测数据模型与无界面演示。
- 运行时配置（延迟/抖动/噪声/队列容量）在构造时固定；`apply_parameter_change` 可更新算法或外部参数并记录事件，但尚无运行时重建管线参数的界面/接口。
- 无头演示使用合成测试帧，不替代世界渲染器与真实渲染闭环；`poc/workbench_demo` 中已显式注明。
- A13 的日志/重放已实现同步确定性范围；异步 worker 调度与墙钟耗时非确定性，仅在元数据中声明，未记录线程交错级轨迹。

# 2026-12-17 近期功能冲刺代码审核修复验证报告

关联：[ADR-054](../adr/054-feature-sprint-review-fixes.md)

## 1. 审核范围与内存安全结论

- 范围：`20de1ee..f30499b`（ADR-046 至 ADR-053 共 10 个提交），关注内存泄漏、悬空引用、业务逻辑、异常处理与实验可复现性。
- 内存/所有权：生产代码 diff 未引入裸 `new/delete/malloc/free`；异步帧存储后台线程在 `Impl::~Impl()` 经 `close_all()` 排空队列并 `join()`；重仿真 tape cursors/观测源使用 `shared_ptr` 或值语义快照；场景编辑/工作区采用值语义与严格往返校验；未发现确定的泄漏或悬空引用。WSL ASan+UBSan 全量测试通过。
- 异常处理：公共边界保留显式错误返回/上下文异常；`run_resimulation`、CLI/工具入口保持 `try/catch` 转换；新增/修改路径未发现异常逃逸导致的未定义行为。

## 2. 审核发现与修复

| 编号 | 严重度 | 位置 | 问题与修复 | 回归测试 |
|---|---|---|---|---|
| R-01 | 重要 | `src/core/resimulation.cpp` | 目标代际重建忽略 `sim_time_ns <= plan.start_time_ns` 的 `manifest_epoch`，误用不可变初始 manifest；修复为先确定代际起始时刻并应用起始前/同刻最新 epoch，仍拒绝中途 epoch | `core.resimulation`：起始 epoch 生效断言 |
| R-02 | 重要 | `src/workbench_ui/replay_workspace.cpp` | `recorded_frame_times_` 按原始日志顺序构建，乱序日志帧步进/`frame_step_index` 错误；修复为按 `(sim_time_ns, sequence)` 排序后从 `generation_events_` 构建 | `core.workbench_logic`：20 ms 在 10 ms 前的乱序日志步进/索引断言 |
| R-03 | 重要 | `src/core/runtime.cpp` | 固定 tape 零 `sample_id` 每步重新分配，导致同一样本每步 fresh、重复 tape 事件与定位融合重复校正；修复为按样本时间保持稳定 ID | `core.resimulation`：全零 sample_id tape 与正常 tape 事件数一致 |
| R-04 | 重要 | `src/core/resimulation.cpp` | `TapeCursor` 用 `std::map` 存储距离传感器，回放顺序变为字典序；修复为首次出现顺序向量 + 索引原位更新 | `core.resimulation`：`z_tof` 先于 `a_tof` 的观测 bundle 顺序断言 |
| R-05 | 重要 | `include/fogrescue/core/resimulation.hpp`、`src/core/resimulation.cpp` | 便利 `run_resimulation` 重载清空原 `model_id`/资产指纹；修复为 `replace_assets=false` 并保留原模型身份与资产（`model:` 前缀仍更新 id） | `core.resimulation`：便利重载保留模型 id 与资产哈希断言 |
| R-06 | 重要 | `poc/resim_rerender/main.cpp` | `--closed-loop` 观测源使用 manifest 原始 `start_time_ns`，重置代际起始更晚时在无快照时刻触发捕获抛错；修复为对齐 `plan.start_time_ns` 与首个计划捕获相位 | `core.render_observation_source`：起点 2 ms / 首捕获 10 ms 对齐测试（89 项检查通过） |
| R-07 | 次要 | `poc/resim_rerender/main.cpp` | 遗留「ONNX classification only」检查拒绝检测 Profile；已移除并使用与 `fogrescue_resim` 相同的后端构造 | 构建 PASS；未额外运行带 ONNX 运行库的 rerender 冒烟（ONNX 检测由既有 `core.onnx_model_algorithm` 覆盖） |
| R-08 | 次要 | `include/fogrescue/core/workbench.hpp`、`src/core/workbench.cpp`、`src/workbench_ui/workbench_session.cpp` | `export_state_json` 未同步异步帧存储回执，导出完整性字段滞后；新增 `refresh_frame_store_integrity()` 并在状态导出前调用 | `core.workbench_frame_store`：同步后 telemetry committed/failed/evicted/flush_ok/resimulation_capable 断言 |
| R-09 | 次要 | `src/core/localization_fusion.cpp` | 直接构造 `enabled=false` 的融合器仍会有效输出；修复为禁用时 reset 不种子化、update 返回 invalid no-op 样本 | `core.localization_fusion`：禁用 no-op 与单调时间断言（92 项检查通过） |

## 3. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug 全量构建 + CTest | PASS | 52/52 passed |
| Windows MSVC Release 全量构建 + CTest | PASS | 52/52 passed |
| WSL Ubuntu-24.04 `linux-gcc-debug` 构建 + CTest | PASS | 52/52 passed |
| WSL Ubuntu-24.04 `linux-gcc-sanitize`（ASan+UBSan）构建 + CTest | PASS | 52/52 passed，无 sanitizer 报告 |
| 图形/渲染目标构建 | PASS | `fogrescue_workbench_gui`、`fogrescue_rerender`、`test_render_observation_source` 构建通过 |
| `core.render_observation_source` | PASS | 89 项检查通过 |
| `core.resimulation` / `core.localization_fusion` / `core.workbench_logic` / `core.workbench_frame_store` | PASS | 1778 / 92 / 416 / 86 项检查通过 |
| C++ 安全 lint / clang-format | PASS | `tools/lint_cpp.py` 通过（188 文件，3 reviewed c-alloc） |
| 文档 / 基线 / 审阅规则门禁 | PASS | `check_docs.py`、`verify_baseline.py`（15/15）、`check_review_rules.py` 与自测通过 |
| TSan / gcov 覆盖率 / clang-tidy / LoongArch | NOT RUN | 本轮未执行，由 CI 复验 |
| A11 实车闭环 / A12 真实性标定 | BLOCKED | 未标定状态不变 |

## 4. 复现命令（仓库根目录）

```powershell
pwsh -NoProfile -File tools/build.ps1 -Preset windows-msvc-debug
pwsh -NoProfile -File tools/build.ps1 -Preset windows-msvc-release
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-debug
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize
cmake --build build/render-poc --target test_render_observation_source fogrescue_rerender fogrescue_workbench_gui
& build/render-poc/tests/test_render_observation_source.exe
uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
uv run --no-sync python tools/review/check_review_rules.py
```

## 5. 已知限制

- R-03 零 `sample_id` 以样本时间作为身份；同一时间戳但内容不同的手写 tape 条目无法区分（应提供唯一 `sample_id`）。
- R-04 距离传感器顺序以 tape 首次出现顺序为准，重仿真中未交付过的配置传感器不会出现。
- R-06 对真实 Workbench 日志（capture phase 0、捕获周期与刷新周期对齐）可正确对齐；自定义 manifest 若捕获相位早于代际起点后首次显示刷新，首帧 screen capture 仍可能因无显示刷新而显式失败。
- R-07 仅移除过时限制，未在无 ONNX Runtime 的环境下额外执行 rerender 真实检测推理冒烟。
- 既有未完成项（完整行为机/物理碰撞响应、标定、H.264/H.265 完整编码、帧存储分段、异步/非确定性状态重建、官方协议/HIL、A11/A12）保持原状态。

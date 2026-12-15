# 2026-12-15 C ABI v3 多速率任务类型与示例插件验证报告

关联：[ADR-038](../adr/038-c-abi-v3-multirate-task-kinds.md)、[ADR-033](../adr/033-system-semantics-sprint.md)、[PLUGIN_CONTRACT.md](../PLUGIN_CONTRACT.md)、[DEVELOPER_PREVIEW.md](../DEVELOPER_PREVIEW.md)

## 1. 完成内容

| 编号 | 状态 | 实现与测试证据 |
|---|---|---|
| ABI3-01 C ABI v3 头文件契约 | PASS | `fogrescue_algorithm.h` 新增 ABI v3 版本/入口 `fogre_algorithm_get_ops_v3`、`fogre_task_kind_t` 1..4、`FOGRE_TASK_KIND_BIT_*`、`fogre_observation_view_v3_t`（task_kind/reserved）与 `fogre_algorithm_ops_v3_t`（accepted_task_kinds/reserved）；`test_c_header_c` 校验字段顺序与枚举/位值 |
| ABI3-02 适配器与动态加载 | PASS | `CAlgorithmAdapter` v3 构造严格校验 struct_size/版本/回调/reserved/掩码（必须含 OBSERVATION、无未知位）；`accepts_task_kind` 绑定掩码；v2/v3 共用观察字段填充；`DynamicAlgorithm` 优先加载 v3→v2→v1 并加锁转发 `accepts_task_kind`；v1/v2 保持 observation-only |
| ABI3-03 Runtime 多速率集成 | PASS | `core.dynamic_algorithm` 以 v3 测试插件 + `MultiRateScheduleConfig(decision 20ms/control 10ms)` 实测：control_task_steps=3、decision_task_steps=1、emergency_task_steps=1，DebugOutput 含 `task=2/3/4`，生效命令含 decision/control/emergency 对应速度/转向；同配置 v2 插件 decision/control 计数为 0 且无命令；reset 归零 |
| ABI3-04 SDK v3 示例插件 | PASS | 新增 `examples/algorithms/multirate_task_controller.c`（默认构建并安装到包 `bin/`）：OBSERVATION 只计数/报告帧、DECISION 根据距离/编码器设目标、CONTROL 带 IMU 偏航阻尼输出命令、EMERGENCY 停车；`core.sdk_examples` 验证能力/分任务行为/调试文本；全部参数标记未标定占位 |
| ABI3-05 测试与文档 | PASS | 新增 `tests/plugins/test_plugin_v3.c`；更新 `test_c_algorithm_adapter.cpp`/`test_dynamic_algorithm.cpp`/`test_c_header.c`/`test_sdk_examples.cpp`/CMake；更新 PLUGIN_CONTRACT、DEVELOPER_PREVIEW、README、examples/README 与 ADR/报告索引 |

## 2. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug CTest | PASS | 46/46 passed（新增 v3 适配器/头文件/动态加载多速率/SDK 示例断言全部通过） |
| Windows MSVC Release CTest | PASS | 46/46 passed（配置本地模型运行库后） |
| WSL Ubuntu-24.04 ASan+UBSan | PASS | `tools/build-wsl.ps1 -Preset linux-gcc-sanitize`：46/46 passed，无 sanitizer 报告 |
| Release ZIP 含 v3 示例插件与头文件 | PASS | 重建包并验证 `bin/fogrescue_example_multirate_task_controller.dll`、`include/fogrescue/c_api/fogrescue_algorithm.h` 与示例源码 |
| Workbench GUI 加载 v3 多速率示例 | PASS | `fogrescue_workbench_gui --active-algorithm=plugin --algorithm-plugin=<multirate example> --sensors=on --multirate=on --decision-ms=20 --control-ms=2.5 --auto-steps=80 --hidden`：delivered_observations=7、decision_task_steps=10、control_task_steps=80、effective_commands=62、algorithm_errors=0，active plugin 正确 |
| lint / clang-format / docs / baseline / review rules | PASS | `lint_cpp.py`（160 files）、`check_docs.py`、`verify_baseline.py`、`check_review_rules.py` 全部 PASS |
| A11 车辆闭环 / A12 真实性标定 | BLOCKED | 未标定状态保持不变 |

## 3. 复现命令（仓库根目录）

```powershell
pwsh -NoProfile -File tools/build.ps1
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize
ctest --test-dir build/windows-msvc-debug -R "c_header|adapter|dynamic_algorithm|sdk_examples" --output-on-failure

uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
uv run --no-sync python tools/review/check_review_rules.py
```

## 4. 已知限制

- v3 仍为实验性 C ABI 草案：无场外定位传输、长度化字符串、沙箱隔离或插件崩溃隔离；跨编译器/CRT ABI 需自行保证。
- 多速率调度周期为可配置工程默认，不代表已确认的官方竞赛时序或真实龙芯微架构；示例算法参数未标定。
- v1/v2 插件保持 observation-only，不会收到 decision/control/emergency 任务；v3 插件只接收其掩码声明接受的任务类型。

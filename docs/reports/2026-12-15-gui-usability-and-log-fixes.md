# 2026-12-15 GUI 实测问题修复验证报告

关联：[ADR-030](../adr/030-gui-usability-and-log-fixes.md)、[ADR-013](../adr/013-workbench-core-experiment-log.md)、[ADR-029](../adr/029-world-observation-fidelity-sprint3.md)、`docs/06_WORKBENCH.md`

## 1. 修复内容

| 实测问题 | 状态 | 修复与证据 |
|---|---|---|
| 事件日志写满后 Reset/时间线失效 | PASS | `ExperimentRecorderConfig::overflow` 新增 `kDropOldest`（默认仍 `kDropNew` 保持 ADR-013）；`WorkbenchSession` 使用 `max_events=8192` 环形缓冲；`update_timeline` 最多扫描最近 400 条新事件并在序列重启时清理旧 UI 时间线；实测 65.9 s 仿真后仍持续更新，Reset 后记录 `session_reset` 并保留新 generation 事件 |
| 带 mission 时遥测面板裁掉传感器/定位/碰撞行 | PASS | 右栏 `telemetry_h=0.34*content_h`、`command_h=0.14*content_h`、行高 16 px；GUI 截图同时显示 mission、pose、sensors、collisions、localization 行 |
| 无法从插件/模型切回 Demo | PASS | 主界面 Controls 与 Algorithm/Model workspace 均新增 `Use Demo`，调用 `WorkbenchSession::set_active_demo_algorithm()`；实测从 Algorithm 页面切插件后再切回 `DemoVisionAlgorithm`，顶部徽标与底部状态同步更新 |
| Algorithm workspace 仍只标注 C ABI v1 | PASS | 标题/状态/hint 更新为 C ABI v1/v2；`algorithm_state.json` 输出 `abi_version=2`、`abi_versions_supported=[1,2]`；`verify_algorithm_workspace.py` 与 `docs/PLUGIN_CONTRACT.md` 同步更新 |
| 无帧传感器步 DebugOutput generation 为 0 | PASS | `SimulationRuntime::apply_algorithm_result` 在 `debug.session_generation==0` 时填充 bundle generation；实测导出的 `debug_output` payload `session_generation=2` 与事件 wrapper 一致 |
| 演示算法失去道路后车辆持续驶出场景 | PASS | `DemoVisionConfig::stop_when_road_lost`（默认 `false` 保持原契约，GUI 配置启用 `true`）在收到无道路实际帧时输出零速/零转角指令；无帧传感器触发步不输出指令；实测车辆在 x≈2.29 m 停稳，不再驶至 x>32 m |
| 虚拟雾区/二维码 overlap 语义不清 | PASS | 遥测碰撞行显示 `collisions=total physical=X virtual_task=Y (uncalibrated)`，保留事件 `interaction` 字段并明确虚拟任务叠交不等同物理碰撞 |

## 2. 自动化与门禁结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug + CTest | PASS | `pwsh -NoProfile -File tools/build.ps1`：41/41 tests passed（新增环形缓冲/Reset、无帧 DebugOutput 代际、道路丢失停车测试） |
| render-poc 渲染测试 | PASS | `ctest --test-dir build/render-poc -R render_observation_source` PASS |
| 工作台 GUI 自动验证 | PASS | `verify_workbench_gui.py --expect-sensors --expect-localization` RESULT PASS |
| Algorithm workspace GUI 自动验证 | PASS | `verify_algorithm_workspace.py --expect-status ready ...` 全部 PASS（含 `abi_version=2`、`abi_versions_supported=[1,2]`） |
| 交互式长时运行与 Reset 导出验证 | PASS | 导出 `build/cua_fix_session/experiment.json`：8192 条保留事件、`dropped_events=31310`，末 5 条为 gen1 事件 → `session_reset(gen1→gen2)` → gen2 `algorithm_timing`/`debug_output`；无帧 `debug_output.payload.session_generation=2` |
| WSL Linux GCC ASan+UBSan | PASS | `pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize`：41 项中 37 passed、4 skipped（Linux 无模型运行库），无 sanitizer 报告 |
| clang-tidy（core/algorithms/workbench_ui） | PASS | 39 files clean |
| `lint_cpp.py` / clang-format | PASS | 144 C/C++ files，0 unhandled safety constructs，formatting PASS |
| 文档门禁 / 基线 / 审阅规则 | PASS | `check_docs.py`、`verify_baseline.py`、`check_review_rules.py`（含新增环形缓冲/Reset/道路丢失停车不变量锚点）均 PASS |
| A11 真实车辆闭环 / A12 真实性标定 | BLOCKED | 车辆参数/接口与实测标定仍待确认 |

## 3. 复现命令（仓库根目录）

```powershell
pwsh -NoProfile -File tools/build.ps1
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize

cmake --build build/render-poc --target fogrescue_renderer test_render_observation_source fogrescue_workbench_gui
ctest --test-dir build/render-poc -R render_observation_source --output-on-failure

build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/fix_ui_gui_verify "ES1-142-B-P4=build/render_poc/qr.png" --auto-steps=160 --sensors=on --sensor-triggered=on --localization=on --collisions=on --mission=config/missions/demo_fog_rescue_experimental.json --entity-path=pedestrian_1=0.05,loop,1.3,0.85,1.4,0.85 --screenshot=build/fix_ui_gui_verify/workbench.png --hidden
uv run --extra poc python tools/poc/verify_workbench_gui.py build/fix_ui_gui_verify --screenshot build/fix_ui_gui_verify/workbench.png --expect-sensors --expect-localization

build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/fix_ui_algo_verify "ES1-142-B-P4=build/render_poc/qr.png" --auto-steps=160 --algorithm-plugin=build/render-poc/tests/fogrescue_test_plugin_a.dll --page=algorithm --screenshot=build/fix_ui_algo_verify/workbench.png --hidden
uv run --extra poc python tools/poc/verify_algorithm_workspace.py build/fix_ui_algo_verify --screenshot build/fix_ui_algo_verify/workbench.png --expect-status ready --expect-plugin-text "plugin_a step=1 gen=1" --expect-speed 0.4 --expect-steering-kind front_wheel_rad --expect-steering-value 0.1

uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
uv run --no-sync python tools/review/check_review_rules.py
uv run --no-sync python tools/run_clang_tidy.py --build-dir build/windows-msvc-debug --clang-tidy "C:/Program Files/LLVM/bin/clang-tidy.exe" --paths src/core --paths src/algorithms --paths src/workbench_ui
```

## 4. 已知限制

- 事件日志仍是有界内存日志：长时间会话导出最近 8192 条事件并记录 `dropped_events`；完整长时回放需要后续文件/分段落盘。
- 虚拟任务叠交事件（如雾区/二维码/行人）按场景 `virtual_collidable` 配置产生，界面与导出以 `interaction=virtual_task` 与 `physical/virtual_task` 计数区分；具体场景可通过数据关闭。
- `stop_when_road_lost` 是未标定 DemoVision 的安全演示策略，不代表官方规则或实车失联语义；核心算法默认仍保持“无道路不输出指令”，Runtime 命令通道保持 sample-and-hold。
- A11 真实车辆闭环与 A12 真实性标定仍 BLOCKED；车辆、定位、传感器与光学参数均为未标定实验假设。

# 2026-12-15 Experiment Manifest v2 与 Replay Workspace 验证报告

关联：[ADR-031](../adr/031-experiment-manifest-v2-and-replay-workspace.md)、[ADR-013](../adr/013-workbench-core-experiment-log.md)、`docs/06_WORKBENCH.md`、`docs/08_DELIVERY_AND_TESTS.md`（A13）

## 1. 完成内容

| 能力 | 状态 | 证据 |
|---|---|---|
| Experiment Manifest v2 | PASS | metadata `manifest_version=2`；`run_config` 完整包含 sensors/localization/target_timing/entity_dynamics/renderer/algorithm_config/control_handoff 等；`mission.rules` 完整；实际导出 `build/replay_log/experiment.json` 验证字段齐全 |
| 可选原始帧录制 | PASS | CLI `--record-frame-pixels=on` 进入 `WorkbenchSessionConfig` 并写入 observe 事件（8 MiB 限额）；生成日志含 7 帧 720×540 RGB8 像素 |
| ReplayWorkspace 核心 | PASS | 严格加载实验 JSON；generation 过滤/切换；时间与事件游标（±100ms/Start/End/Prev/Next）；1x 播放与末尾自动停止；记录帧 base64 解码（RGB8/BGR8/Gray8）与缓存；错误/未配置态；`core.workbench_logic` 新增 182 checks 回归 |
| Replay GUI 页面 | PASS | `--page=replay --replay-log=<experiment.json>` 使用真实日志生成 `replay_state.json`；`verify_replay_workspace.py` 检查截图、状态、选中事件、manifest 摘要与解码帧全部 PASS（screenshot 1600×900，2987 colors） |
| 自动验证脚本 | PASS | 新增 `tools/poc/verify_replay_workspace.py`；同时更新 `verify_algorithm_workspace.py` 对 ABI v2 的检查、`verify_workbench_gui.py` 与回归锚点 |
| 既有功能回归 | PASS | Windows CTest 41/41；renderer 测试；`verify_workbench_gui.py --expect-sensors --expect-localization` 全部 PASS |

## 2. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug + CTest | PASS | `pwsh -NoProfile -File tools/build.ps1`：41/41 tests passed（`core.workbench_logic` 182 checks） |
| render-poc 渲染测试 | PASS | `ctest --test-dir build/render-poc -R render_observation_source` PASS |
| Replay GUI 自动验证 | PASS | `verify_replay_workspace.py build/replay_view ... --expect-status loaded --expect-frame --expect-generation 1` RESULT PASS |
| Workbench GUI 回归 | PASS | `verify_workbench_gui.py --expect-sensors --expect-localization` RESULT PASS |
| WSL Linux GCC ASan+UBSan | PASS | 见下方实测命令；41 项中 37 passed、4 skipped，无 sanitizer 报告 |
| clang-tidy（core/algorithms/workbench_ui） | PASS | 39 files clean |
| `lint_cpp.py` / clang-format | PASS | 144+ 文件 formatting PASS，0 unhandled safety constructs |
| 文档门禁 / 基线 / 审阅规则 | PASS | `check_docs.py`、`verify_baseline.py`、`check_review_rules.py` 均 PASS |
| A11 真实车辆闭环 / A12 真实性标定 | BLOCKED | 车辆参数/接口与实测标定仍待确认 |

## 3. 复现命令（仓库根目录）

```powershell
pwsh -NoProfile -File tools/build.ps1
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize

cmake --build build/render-poc --target fogrescue_renderer test_render_observation_source fogrescue_workbench_gui
ctest --test-dir build/render-poc -R render_observation_source --output-on-failure

# 录制带像素的实验日志
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/replay_log "ES1-142-B-P4=build/render_poc/qr.png" --auto-steps=80 --record-frame-pixels=on --sensors=on --sensor-triggered=on --mission=config/missions/demo_fog_rescue_experimental.json --screenshot=build/replay_log/workbench.png --hidden

# 回放页面自动验证
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/replay_view "ES1-142-B-P4=build/render_poc/qr.png" --auto-steps=10 --page=replay --replay-log=build/replay_log/experiment.json --screenshot=build/replay_view/workbench.png --hidden
uv run --extra poc python tools/poc/verify_replay_workspace.py build/replay_view --screenshot build/replay_view/workbench.png --expect-status loaded --expect-frame --expect-generation 1

uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
uv run --no-sync python tools/review/check_review_rules.py
```

## 4. 已知限制

- 回放仅展示记录事件/命令/录制像素；未保存完整世界快照与任意视角重渲染；“离线证据，非实时”已在回放画面中明确标注。
- 回放播放为 1x 墙钟推进；未实现可变倍速、事件过滤/搜索、二进制分段日志。
- Manifest v2 记录配置与摘要，不含依赖库二进制哈希和实测标定参数；A11/A12 继续 BLOCKED。

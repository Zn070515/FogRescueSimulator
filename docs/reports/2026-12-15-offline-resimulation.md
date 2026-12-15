# 2026-12-15 离线确定性重仿真与替换算法分支验证报告

关联：[ADR-036](../adr/036-offline-resimulation-and-branch-execution.md)、[ADR-035](../adr/035-binary-frame-store-and-replay.md)、[ADR-033](../adr/033-system-semantics-sprint.md)、[DEVELOPER_PREVIEW.md](../DEVELOPER_PREVIEW.md)

## 1. 完成内容

| 编号 | 状态 | 实现与测试证据 |
|---|---|---|
| RS-01 计划加载与 Manifest 重建 | PASS | 新增 `include/fogrescue/core/resimulation.hpp` / `src/core/resimulation.cpp`：从日志/Manifest 重建 scene、session、观察/指令管线、sensors、localization、collisions、target_timing、multirate、entity_dynamics、mission、virtual_frame_transform/task pose source、control handoff、TestVehicleStub 初始位姿（由 renderer 初始虚拟位姿逆变换恢复）；`build_metadata_json` 增补记录 `target_timing.mode` 与 `observation.order_policy` |
| RS-02 帧输入与缺失语义 | PASS | accepted frame_submit 才重放；像素从 FGFS 侧车（引用元数据/CRC/record_index 校验）或旧内联 Base64 解码，不合成像素；末尾无观测的 trailing pending 帧后缀跳过并记录 warning/从基线对比排除；非后缀缺像素、sidecar 缺失、dropped events、未接受提交均显式报错；`core.resimulation` 覆盖正常/缺侧车/异步/parameter_change/中途切换/未知 generation/尾随 pending |
| RS-03 确定性重执行与事件对比 | PASS | 新 `WorkbenchController` 在选定 generation 起始时间（必要时 reset）重执行，按原提交时间注入原始 capture/delivery/source/frame_id 帧并推进到该 generation 末尾；归一化比较确定性事件（剔除 session_generation、像素存储字段、frame_submit delivery_time、wall_duration_ns、target_deadline_missed）并输出 matched/mismatched/first_mismatches/comparison JSON/生成日志 |
| RS-04 同算法复现 | PASS | `core.resimulation` 在含 sensors/localization/collisions/mission/entity_dynamics/multirate/target_timing 的确定性实验中重跑同一 DemoVision 配置：`matches_original=true`、`mismatched_events=0`（含 generation 2 reset 场景 `generated_generation=2` 匹配）；真实 GUI 录制日志（17 帧、2 个尾随 pending）重跑：`frames_submitted=17, frames_skipped_pending=2, matched_events=84, mismatched_events=0, matches_original=true`，`--require-match` 退出码 0 |
| RS-05 替换算法分支 | PASS | `core.resimulation` 加载 C ABI v2 插件替换实验：执行成功、`matches_original=false`、`mismatched_events>0`、生成日志出现插件命令（original_speed=0.6, steer=0.05）；CLI 对 GUI 日志用 `examples/fogrescue_example_cv_road_centering` 分支：`original=84, generated=84, matched=51, mismatched=33`，退出码 0（无 `--require-match`） |
| RS-06 CLI 与文档 | PASS | 新增 `fogrescue_resim`（默认构建，安装至 Developer Preview `bin/`），支持 `demo`（从 Manifest 读取 DemoVisionConfig）、`plugin` C ABI、`model` ONNX/TFLite、`--generation`、`--out`、`--report`、`--require-match`；更新 README、DEVELOPER_PREVIEW、docs/README、adr/README |

## 2. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug CTest | PASS | 46/46 passed（新增 `core.resimulation`，覆盖同算法复现、插件分支、generation reset、异步/中途变更/丢事件/缺侧车/尾随 pending 等反例） |
| Windows MSVC Release CTest | PASS | 46/46 passed（配置本地模型运行库后） |
| WSL Ubuntu-24.04 ASan+UBSan | PASS | `tools/build-wsl.ps1 -Preset linux-gcc-sanitize`：46/46 passed，无 sanitizer 报告 |
| GUI 真实录制 → 同算法重仿真 CLI | PASS | GUI 以 `--frame-store=on --frame-store-budget-mb=64 --frame-store-stride=1 --sensors=on --localization=on --collisions=on --mission=... --entity-path=...` 录制 160 步；`fogrescue_resim ... --algorithm=demo --require-match`：`frames_submitted=17, skipped_pending=2, matched=84, mismatched=0, matches_original=true`，退出 0 |
| GUI 真实录制 → 插件替换分支 CLI | PASS | 同一日志 `--algorithm=plugin --plugin=<example cv plugin>`：`frames_submitted=17, skipped_pending=2, original_event_count=84, generated_event_count=84, matched=51, mismatched=33, matches_original=false`，退出 0 |
| 侧车预算淘汰边界 | PASS | 用 16 MiB 侧车预算录制 19 帧导致早期记录被 `drop_oldest` 淘汰时，重仿真显式报错 `frame store record 0 not found (evicted or missing) for frame_id 1`，不伪造像素 |
| Developer Preview ZIP 含 `fogrescue_resim` | PASS | Release 包重建并解压验证 `bin/fogrescue_resim.exe` 与 `include/fogrescue/core/resimulation.hpp` |
| lint / clang-format / docs / baseline / review rules | PASS | `lint_cpp.py`、`check_docs.py`、`verify_baseline.py`、`check_review_rules.py` 全部 PASS |
| A11 车辆闭环 / A12 真实性标定 | BLOCKED | 未标定状态保持不变 |

## 3. 复现命令（仓库根目录）

```powershell
pwsh -NoProfile -File tools/build.ps1
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize

# 带完整侧车（不淘汰）的 GUI 录制
build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/resim_run/rec2 "ES1-142-B-P4=build/render_poc/qr.png" --frame-store=on --frame-store-budget-mb=64 --frame-store-stride=1 --sensors=on --localization=on --collisions=on --mission=config/missions/demo_fog_rescue_experimental.json --entity-path=pedestrian_1=0.1,pingpong,1.35,0.85,1.35,1.15 --auto-steps=160 --hidden --screenshot=build/resim_run/rec2/workbench.png

# 同算法确定性重仿真（要求完全匹配）
build/windows-msvc-debug/poc/resim/fogrescue_resim.exe build/resim_run/rec2/experiment.json --algorithm=demo --out=build/resim_run/demo_resim.json --report=build/resim_run/demo_report.json --require-match

# 替换为 C ABI 插件分支重执行
build/windows-msvc-debug/poc/resim/fogrescue_resim.exe build/resim_run/rec2/experiment.json --algorithm=plugin --plugin=build/render-poc/examples/fogrescue_example_cv_road_centering.dll --out=build/resim_run/plugin_resim.json --report=build/resim_run/plugin_report.json

uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
uv run --no-sync python tools/review/check_review_rules.py
```

## 4. 已知限制

- 仅支持 `deterministic_synchronous`；异步 worker、中途 `parameter_change`、运行中切换算法、日志 `dropped_events>0`、被拒绝的帧提交均显式拒绝。
- 重仿真将录制帧作为算法输入，不重新渲染拍屏/光学链路，也不提供任意时刻世界状态快照重建/分支状态保存；传感器/定位/实体/碰撞/任务按 Manifest+seed 重新计算。
- 已交付帧必须有像素（FGFS `frame-store-stride=1` 且预算未淘汰早期记录，或旧内联 Base64）；末尾尚未交付的 trailing pending 帧可跳过并给出 warning。
- 车辆仅支持未标定 `TestVehicleStub`（test_speed_scale=1.0）；A11/A12 保持 BLOCKED；重仿真输出日志默认不录制像素。

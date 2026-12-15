# 2026-12-15 实验性动态实体行为（停留/让行）验证报告

关联：[ADR-039](../adr/039-experimental-entity-behaviors.md)、[ADR-034](../adr/034-developer-preview-and-experimental-scenes.md)、[ADR-036](../adr/036-offline-resimulation-and-branch-execution.md)、[DEVELOPER_PREVIEW.md](../DEVELOPER_PREVIEW.md)

## 1. 完成内容

| 编号 | 状态 | 实现与测试证据 |
|---|---|---|
| EB-01 行为配置与加载器 | PASS | 新增 `EntityBehaviorMode { kDwellPatrol, kYieldToVehicle }` 与 `EntityBehaviorSpec`；严格 JSON 加载器 `load_entity_behaviors_from_json/file()` 校验 schema/status/未知字段/重复 id/路点/停留数组/延迟/让行半径/模式约束；`core.entity_dynamics` 覆盖有效配置及缺失 yield 距离、非法 dwell 数、未知字段、坏 schema、非正速度、重合路点、重复 id、motion/path 冲突等拒绝 |
| EB-02 确定性逐步行为引擎 | PASS | `EntityDynamicsEngine::update_step(time, dt, vehicle_pose)` 实现 start_delay、按路点 dwell（loop 闭合段/pingpong 折返事件）、yield 半径暂停 + resume_delay 恢复、reset 复位；旧 `update(time)` 保持原 motion/path 语义；负 dt 拒绝；测试覆盖 dwell 停留/恢复、pingpong 反向、yield 暂停/延迟恢复、start_delay、legacy 路径语义 |
| EB-03 Runtime 集成 | PASS | SimulationRuntime 构造/reset 以 dt=0 初始化/reset 行为状态，每个物理步传入权威 `next_pose` 与 `step_ns` 调用 `update_step()`，实体状态原子进入快照，供碰撞/任务判定使用 |
| EB-04 Manifest/重仿真/CLI | PASS | Manifest v4 `entity_dynamics.behaviors` 记录全部行为字段；`core.resimulation` 重建 behaviors；CLI 新增 `--entity-behaviors=<json>`；示例 `config/behaviors/exp_intersection_pedestrians.json`（yield + dwell 两名行人） |
| EB-05 重仿真匹配 | PASS | `core.resimulation`：让行行人+车辆碰撞场景重建后归一化事件完全匹配（如错误重建为普通路径/缺失行为将改变 collision 事件）；真实 GUI 路口场景加载示例行为文件录制 → 同算法重仿真：`frames_submitted=22, skipped_pending=2, matched_events=110, mismatched_events=0, matches_original=true` |
| EB-06 文档 | PASS | 新增 ADR-039/本报告，更新 README、DEVELOPER_PREVIEW、config/README、docs 索引；明确不是完整行人行为机/官方规则 |

## 2. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug CTest | PASS | 46/46 passed（`core.entity_dynamics`、`core.resimulation` 扩充行为用例通过） |
| Windows MSVC Release CTest | PASS | 46/46 passed（配置本地模型运行库后） |
| WSL Ubuntu-24.04 ASan+UBSan | PASS | `tools/build-wsl.ps1 -Preset linux-gcc-sanitize`：46/46 passed，无 sanitizer 报告 |
| GUI 路口场景行为运行与校验 | PASS | `exp_intersection_signs` + `--entity-behaviors=config/behaviors/exp_intersection_pedestrians.json --sensors=on --collisions=on --mission=... --frame-store=on --frame-store-stride=1`：`verify_workbench_gui.py --expect-scene-id exp_intersection_signs --expect-sensors` RESULT PASS |
| GUI 日志同算法重仿真 | PASS | `fogrescue_resim --algorithm=demo --require-match`：22 帧注入、2 尾随 pending 跳过、110 事件匹配、0 不匹配，退出 0 |
| Release ZIP 含 behaviors 示例配置 | PASS | 重建包并验证 `share/FogRescue/config/behaviors/exp_intersection_pedestrians.json` 存在 |
| lint / clang-format / docs / baseline / review rules | PASS | `lint_cpp.py`、`check_docs.py`、`verify_baseline.py`、`check_review_rules.py` 全部 PASS |
| A11 车辆闭环 / A12 真实性标定 | BLOCKED | 未标定状态保持不变 |

## 3. 复现命令（仓库根目录）

```powershell
pwsh -NoProfile -File tools/build.ps1
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize

build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/exp_intersection_signs.json build/behavior_run "EXP-INT-0001=build/devpreview_run/qr_int.png" --entity-behaviors=config/behaviors/exp_intersection_pedestrians.json --sensors=on --collisions=on --mission=config/missions/exp_intersection_signs_experimental.json --frame-store=on --frame-store-budget-mb=64 --frame-store-stride=1 --auto-steps=200 --hidden --screenshot=build/behavior_run/workbench.png
uv run --extra poc python tools/poc/verify_workbench_gui.py build/behavior_run --screenshot build/behavior_run/workbench.png --expect-scene-id exp_intersection_signs --expect-sensors
build/windows-msvc-debug/poc/resim/fogrescue_resim.exe build/behavior_run/experiment.json --algorithm=demo --report=build/behavior_run/report.json --require-match

uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
uv run --no-sync python tools/review/check_review_rules.py
```

## 4. 已知限制

- 仅支持两类脚本化实验行为（dwell_patrol / yield_to_vehicle），不是完整行人行为机：无意图规划、社交避让、信号灯/规则遵从、实体-实体碰撞物理响应；yield 距离为参考点平面距离，不含包围盒尺寸/传感器推理。
- 行为语义要求固定物理步的 `update_step()` 调用；旧 `update(time)` 对行为实体按普通路径求值；外部任意 dt 序列会影响结果。
- 行为参数为未标定实验假设，非官方规则；A11/A12 保持 BLOCKED。

# 2026-12-17 场景反射率与布局诊断验证报告

关联：[ADR-056](../adr/056-scene-reflectivity-and-layout-diagnostics.md)、[ADR-026](../adr/026-fog-attenuated-range-sensors.md)、[ADR-053](../adr/053-scene-entity-editing-and-map.md)、[ADR-055](../adr/055-scene-workspace-undo-and-map-interaction.md)

## 1. 完成内容

| 编号 | 状态 | 实现与测试证据 |
|---|---|---|
| S1 场景实体距离反射率 | PASS | `EntityDefinition.range_reflectivity`（默认 1.0）；场景 JSON 可选 `"range_reflectivity"` 有限且 ∈ [0,1]；`SensorSuite` 构造校验并为最近命中实体计算返回概率 `reflectivity * exp(-extinction·range)`（0 不返回、1 保持旧随机序列、其余一次均匀抽样后应用 dropout/噪声）；`SceneEditor::set_entity_range_reflectivity` 与 `scene_to_json` 往返；`core.scene` 94 项、`core.sensors` 226 项、`core.scene_editor` 318 项检查通过 |
| S2 Scene Workspace 反射率与布局诊断 | PASS | `SceneEntityInfo` 导出 `range_reflectivity`，`adjust_reflectivity` 钳制 [0,1]；`SceneEditor::layout_warnings()` 检测 `out_of_arena`（圆柱/旋转矩形足迹 AABB 越出竞技场）与 `physical_overlap`（physical + collidable 两两重叠，复用 `entity_vs_entity_xy`）；`scene_state.json` 导出 `layout_warning_count/layout_warnings`；Scene 页新增 `range_reflectivity` ±0.1 行与黄色首条布局警告；`core.workbench_logic` 514 项检查通过 |
| 文档/验证脚本 | PASS | README、`docs/DEVELOPER_PREVIEW.md`、ADR-056、`docs/README.md`、`docs/adr/README.md` 更新；`tools/poc/verify_scene_workspace.py` 新增 `--expect-layout-warning-count`；基线 `docs/01–09` 与 `MANIFEST.json` 未改动 |

## 2. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug 全量构建 + CTest | PASS | 52/52 passed |
| Windows MSVC Release 全量构建 + CTest | PASS | 52/52 passed |
| WSL Ubuntu-24.04 `linux-gcc-debug` 构建 + CTest | PASS | 52/52 passed |
| WSL Ubuntu-24.04 `linux-gcc-sanitize`（ASan+UBSan）构建 + CTest | PASS | 52/52 passed，无 sanitizer 报告 |
| `core.scene` / `core.sensors` / `core.scene_editor` / `core.workbench_logic` | PASS | 94 / 226 / 318 / 514 项检查通过 |
| CI 等价 GUI Release 构建（`FOGRE_WARNINGS_AS_ERRORS=ON`）+ 非 OpenGL CTest | PASS | 干净重建 + CTest 通过 |
| GUI Scene Workspace 自动模式 | PASS | `--page=scene --scene-auto-ops=entities --scene-save=...` rc=0；`verify_scene_workspace.py --expect-entity-count 8 --expect-selected-id obstacle_barrel_1_copy --expect-absent-entity-id obstacle_added_1 --expect-undo-depth 4 --expect-redo-depth 0 --expect-layout-warning-count 1 --saved-scene ...` PASS（复制体 `obstacle_barrel_1_copy` 与桶重叠产生 1 条 `physical_overlap` 警告）；截图确认新增 `range_reflectivity = 1.000` 行、`layout_warnings=1` 与黄色警告文本显示正确 |
| C++ 安全 lint / clang-format | PASS | `tools/lint_cpp.py` 通过（190 文件，3 reviewed c-alloc） |
| 文档 / 基线 / 审阅规则门禁 | PASS | `check_docs.py`、`verify_baseline.py`（15/15）、`check_review_rules.py` 与自测通过 |
| TSan / gcov 覆盖率 / clang-tidy / LoongArch | NOT RUN | 本轮未执行，由 CI 复验 |
| A11 实车闭环 / A12 真实性标定 | BLOCKED | 未标定状态不变 |

## 3. 复现命令（仓库根目录）

```powershell
pwsh -NoProfile -File tools/build.ps1 -Preset windows-msvc-debug
pwsh -NoProfile -File tools/build.ps1 -Preset windows-msvc-release
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-debug
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize
cmake --build build/render-poc --target fogrescue_workbench_gui --clean-first
& build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/f4_scene_out "ES1-142-B-P4=build/render_poc/qr.png" --page=scene --scene-save=build/f4_scene_saved.json --scene-auto-ops=entities --auto-steps=40 --screenshot=build/f4_scene_out/workbench.png --hidden
uv run --extra poc python tools/poc/verify_scene_workspace.py build/f4_scene_out --screenshot build/f4_scene_out/workbench.png --expect-status loaded --expect-dirty --expect-saved --expect-entity-count 8 --expect-save-count 1 --expect-selected-id obstacle_barrel_1_copy --expect-entity-id obstacle_barrel_1_copy --expect-absent-entity-id obstacle_added_1 --expect-undo-depth 4 --expect-redo-depth 0 --expect-layout-warning-count 1 --saved-scene build/f4_scene_saved.json
uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
uv run --no-sync python tools/review/check_review_rules.py
uv run --no-sync python tools/review/test_check_review_rules.py -v
```

## 4. 已知限制

- `range_reflectivity` 为单标量返回概率近似（不建模入射角、材质频率响应、多径/镜面反射或雷达/ToF 差异，不改变距离测量值），默认 1.0 保持旧行为；全部未标定。
- 布局诊断仅提示静态实体足迹越界与 physical+collidable 障碍两两重叠，不检查虚拟层重叠（雾区覆盖道路等属预期设计）、不判断路网拓扑/语义冲突，不阻止保存；复制实体的 +0.1 m 偏移可能立即产生重叠警告。
- 本机 Windows 中文区域下 Ninja 无法正确解析本地化 MSVC `showIncludes`，GUI 增量构建不会感知头文件变化；修改公共头文件后本地 GUI 需 `--clean-first` 重建（CI 英文环境不受影响，已通过 CI 等价干净 GUI Release 构建验证）。
- 既有未完成项（完整行为机/物理碰撞响应、标定、H.264/H.265 完整编码、帧存储分段、异步/非确定性状态重建、官方协议/HIL、A11/A12）保持原状态。

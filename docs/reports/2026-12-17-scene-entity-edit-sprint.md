# 2026-12-17 Scene Workspace 二期（实体增删复制与俯视地图）验证报告

关联：[ADR-053](../adr/053-scene-entity-editing-and-map.md)、[ADR-047](../adr/047-feature-surface-sprint.md)

## 1. 完成内容

| 编号 | 状态 | 实现与测试证据 |
|---|---|---|
| E1 `SceneEditor` 实体生命周期 | PASS | `add_entity`/`remove_entity`/`duplicate_entity`（可选有限偏移）全部经 `scene_to_json` → `load_scene_from_json` 严格往返校验，空/重复/未知 id 与非有限偏移显式报错且失败保留原文档与计数；`reset()` 回退全部增删复制；`core.scene_editor` 237 项检查通过 |
| E2 `SceneWorkspace` 实体操作 | PASS | `duplicate_selected`（唯一 `<id>_copy` 后缀、x+0.1 m、选中新实体）、`add_obstacle`（竞技场中心未标定示例 `obstacle_added_N`：physical/real_obstacle/box 0.4×0.4×0.5 m、碰撞/可见标志开启）、`remove_selected`（刷新并收敛选中索引）；保存/复位与未配置状态拒绝；`core.workbench_logic` 404 项检查通过 |
| E3 图形工作台 Scene 页地图与按钮 | PASS | 左栏拆分为实体列表 + `SCENE MAP (top-down, click selects)` 俯视地图面板（竞技场等比适配、0.5/1 m 网格、kind 着色、不可见灰暗、按 yaw 旋转矩形/圆形足迹、选中强调、点击足迹选择实体）；右栏新增 `Dup`/`Del`/`AddObs` 按钮与状态反馈；自动模式新增 `--scene-auto-ops=entities`（依次复制/新增/删除后校验保存，默认旧流程不变）；`tools/poc/verify_scene_workspace.py` 新增 `--expect-entity-id`/`--expect-absent-entity-id` 校验状态与保存 JSON |
| 文档 | PASS | README、`docs/DEVELOPER_PREVIEW.md`、ADR-053、`docs/README.md`、`docs/adr/README.md` 更新；基线 `docs/01–09` 与 `MANIFEST.json` 未改动 |

## 2. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug 全量构建 + CTest | PASS | 52/52 passed |
| Windows MSVC Release 全量构建 + CTest | PASS | 52/52 passed |
| `core.scene_editor` / `core.workbench_logic` | PASS | 237 / 404 项检查通过 |
| WSL Ubuntu-24.04 `linux-gcc-debug` 构建 + CTest | PASS | 52/52 passed（GCC warnings-as-errors） |
| 图形工作台构建 | PASS | `fogrescue_workbench_gui` 编译链接通过 |
| GUI Scene Workspace 自动模式（实体操作） | PASS | `demo_fog_rescue.json` + `--page=scene --scene-save=build/sprint2_scene_saved.json --scene-auto-ops=entities --auto-steps=40 --hidden` rc=0；`verify_scene_workspace.py --expect-entity-count 8 --expect-selected-id obstacle_barrel_1_copy --expect-entity-id obstacle_barrel_1_copy --expect-absent-entity-id obstacle_added_1 --saved-scene ...` PASS；截图已人工查看，俯视地图竞技场/道路/边界/雾区/行人/圆形障碍位置与朝向正确 |
| GUI Scene Workspace 旧自动流程兼容 | PASS | 不传 `--scene-auto-ops` 时 entity_count=7、selected=`obstacle_barrel_1`，旧验证参数 PASS |
| C++ 安全 lint / clang-format | PASS | `tools/lint_cpp.py` 通过（188 文件，3 reviewed c-alloc，clang-format 通过） |
| 文档 / 基线 / 审阅规则门禁 | PASS | `check_docs.py`、`verify_baseline.py`（15/15）、`check_review_rules.py` 与自测通过 |
| WSL Sanitizer / TSan / Release+UBSan / gcov 覆盖率 / clang-tidy / LoongArch | NOT RUN | 本轮未执行，由 CI 复验 |
| A11 实车闭环 / A12 真实性标定 | BLOCKED | 未标定状态不变 |

## 3. 复现命令（仓库根目录）

```powershell
pwsh -NoProfile -File tools/build.ps1 -Preset windows-msvc-debug
pwsh -NoProfile -File tools/build.ps1 -Preset windows-msvc-release
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-debug
cmake --build build/render-poc --target fogrescue_workbench_gui
& build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/sprint2_scene_out "ES1-142-B-P4=build/render_poc/qr.png" --page=scene --scene-save=build/sprint2_scene_saved.json --scene-auto-ops=entities --auto-steps=40 --screenshot=build/sprint2_scene_out/workbench.png --hidden
uv run --extra poc python tools/poc/verify_scene_workspace.py build/sprint2_scene_out --screenshot build/sprint2_scene_out/workbench.png --expect-status loaded --expect-dirty --expect-saved --expect-entity-count 8 --expect-save-count 1 --expect-selected-id obstacle_barrel_1_copy --expect-entity-id obstacle_barrel_1_copy --expect-absent-entity-id obstacle_added_1 --saved-scene build/sprint2_scene_saved.json
uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
uv run --no-sync python tools/review/check_review_rules.py
uv run --no-sync python tools/review/test_check_review_rules.py -v
```

## 4. 已知限制

- 仍为离线编辑：修改在下次场景加载/运行时生效，不热更新当前运行中的世界会话，不隐式覆盖源场景文件。
- 地图为只读俯视预览 + 点选：不支持拖拽几何、缩放/平移、地图内直接增删、路网/拓扑编辑或实体类型/层/形状选择器；`AddObs` 仅添加固定尺寸的未标定示例现实障碍；无撤销/重做栈（`Reset` 恢复整份加载文档）。
- 新增/复制实体仅做场景 JSON 严格一致性校验，不检查与既有实体重叠、越界或物理合理性；示例障碍尺寸/偏移为实验占位值，不代表比赛规则或实车标定。
- 既有未完成项（定位融合标定、完整行为机/物理碰撞响应、标定、H.264/H.265 完整编码、帧存储分段、异步/非确定性状态重建、官方协议/HIL、A11/A12）保持原状态。

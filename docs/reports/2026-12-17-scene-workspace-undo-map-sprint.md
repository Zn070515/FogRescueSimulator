# 2026-12-17 Scene Workspace 三期（撤销/重做与地图交互）验证报告

关联：[ADR-055](../adr/055-scene-workspace-undo-and-map-interaction.md)、[ADR-047](../adr/047-feature-surface-sprint.md)、[ADR-053](../adr/053-scene-entity-editing-and-map.md)

## 1. 完成内容

| 编号 | 状态 | 实现与测试证据 |
|---|---|---|
| U1 `SceneEditor` 有界撤销/重做 | PASS | `undo/redo/can_undo/can_redo/undo_depth/redo_depth`；每次成功 commit 压入前一文档+edit_count 值语义快照（上限 128），新编辑清空 redo，save/validate 不入历史，reset 清空两栈；`core.scene_editor` 284 项检查通过 |
| U2 `SceneWorkspace` 撤销/重做与绝对坐标移动 | PASS | `undo/redo` 清除 saved 状态并更新 `last_edit`/错误；`move_selected_to(x,y)` 保留 z、经严格校验一次提交；状态导出/`scene_state.json` 新增 `undo_depth`/`redo_depth`；`core.workbench_logic` 495 项检查通过 |
| M1 纯逻辑场景地图模块 | PASS | 新增无 raylib 依赖的 `src/workbench_ui/scene_map.{hpp,cpp}`：`SceneMapTransform` 等比适配/坐标变换/光标锚定缩放（0.5–8×）/平移中心限制；`scene_entity_contains` 圆柱与旋转矩形足迹命中；`SceneMapInteraction` 跨帧视图与手势状态；`core.workbench_logic` 测试覆盖变换往返、缩放锚点、平移/缩放限制、命中测试与 ensure/reset |
| M2 图形工作台地图交互与按钮 | PASS | Scene 页地图支持滚轮缩放、右键/中键平移、左键拖拽实体（3 px 阈值、实时预览、释放时一次 `move_selected_to` 提交、失焦取消）、scissor 裁剪与页脚提示；右栏新增 `Undo`/`Redo` 按钮（按历史深度启用）与 `Ctrl+Z`/`Ctrl+Y`；自动模式 `--scene-auto-ops=entities` 在删除后追加 undo+redo 往返；`tools/poc/verify_scene_workspace.py` 新增 `--expect-undo-depth`/`--expect-redo-depth` |
| 文档 | PASS | README、`docs/DEVELOPER_PREVIEW.md`、ADR-055、`docs/README.md`、`docs/adr/README.md` 更新；基线 `docs/01–09` 与 `MANIFEST.json` 未改动 |

## 2. 验证结果

| 项目 | 状态 | 证据 |
|---|---|---|
| Windows MSVC Debug 全量构建 + CTest | PASS | 52/52 passed |
| Windows MSVC Release 全量构建 + CTest | PASS | 52/52 passed |
| WSL Ubuntu-24.04 `linux-gcc-debug` 构建 + CTest | PASS | 52/52 passed |
| WSL Ubuntu-24.04 `linux-gcc-sanitize`（ASan+UBSan）构建 + CTest | PASS | 52/52 passed，无 sanitizer 报告 |
| `core.scene_editor` / `core.workbench_logic` | PASS | 284 / 495 项检查通过 |
| 图形工作台构建 | PASS | `fogrescue_workbench_gui` 编译链接通过 |
| GUI Scene Workspace 自动模式（含 undo/redo） | PASS | `demo_fog_rescue.json` + `--page=scene --scene-save=build/f3_scene_saved.json --scene-auto-ops=entities --auto-steps=40 --hidden` rc=0；`verify_scene_workspace.py --expect-entity-count 8 --expect-selected-id obstacle_barrel_1_copy --expect-entity-id obstacle_barrel_1_copy --expect-absent-entity-id obstacle_added_1 --expect-undo-depth 4 --expect-redo-depth 0 --saved-scene ...` PASS；截图已查看，地图页脚/缩放说明、Undo/Redo 按钮与实体显示正确 |
| GUI Scene Workspace 旧自动流程兼容 | PASS | 不传 `--scene-auto-ops` 时 entity_count=7、selected=`obstacle_barrel_1`，旧验证参数 PASS |
| C++ 安全 lint / clang-format | PASS | `tools/lint_cpp.py` 通过（190 文件，3 reviewed c-alloc） |
| 文档 / 基线 / 审阅规则门禁 | PASS | `check_docs.py`、`verify_baseline.py`（15/15）、`check_review_rules.py` 与自测通过 |
| WSL TSan / gcov 覆盖率 / clang-tidy / LoongArch | NOT RUN | 本轮未执行，由 CI 复验 |
| A11 实车闭环 / A12 真实性标定 | BLOCKED | 未标定状态不变 |

## 3. 复现命令（仓库根目录）

```powershell
pwsh -NoProfile -File tools/build.ps1 -Preset windows-msvc-debug
pwsh -NoProfile -File tools/build.ps1 -Preset windows-msvc-release
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-debug
pwsh -NoProfile -File tools/build-wsl.ps1 -Preset linux-gcc-sanitize
cmake --build build/render-poc --target fogrescue_workbench_gui
& build/render-poc/src/workbench_ui/fogrescue_workbench_gui.exe config/scenes/demo_fog_rescue.json build/f3_scene_out "ES1-142-B-P4=build/render_poc/qr.png" --page=scene --scene-save=build/f3_scene_saved.json --scene-auto-ops=entities --auto-steps=40 --screenshot=build/f3_scene_out/workbench.png --hidden
uv run --extra poc python tools/poc/verify_scene_workspace.py build/f3_scene_out --screenshot build/f3_scene_out/workbench.png --expect-status loaded --expect-dirty --expect-saved --expect-entity-count 8 --expect-save-count 1 --expect-selected-id obstacle_barrel_1_copy --expect-entity-id obstacle_barrel_1_copy --expect-absent-entity-id obstacle_added_1 --expect-undo-depth 4 --expect-redo-depth 0 --saved-scene build/f3_scene_saved.json
uv run python tools/lint_cpp.py
uv run python tools/check_docs.py
uv run python tools/verify_baseline.py
uv run --no-sync python tools/review/check_review_rules.py
uv run --no-sync python tools/review/test_check_review_rules.py -v
```

## 4. 已知限制

- 撤销历史最多 128 条且保存整份场景快照；`save()` 不进入历史，保存后 undo 会清除 `saved` 标志；无撤销树/分支历史。
- 地图拖拽仅移动实体 XY（保留 z），不做拖拽旋转/缩放、越界/重叠检查、吸附或碰撞避让；鼠标手势未做自动化输入注入，由纯变换/命中单元测试、`move_selected_to` 状态测试与自动模式冒烟覆盖。
- 仍不提供路径/拓扑编辑、地图内直接创建/删除（使用 `AddObs`/`Del`）、实体类型选择器或可视化管理器；编辑仍为离线修改，在下次场景加载/运行时生效。
- 既有未完成项（完整行为机/物理碰撞响应、标定、H.264/H.265 完整编码、帧存储分段、异步/非确定性状态重建、官方协议/HIL、A11/A12）保持原状态。

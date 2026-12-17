# ADR-055: Scene Workspace 三期——撤销/重做与地图缩放/平移/拖拽移动

- **日期**：2026-12-17
- **状态**：Accepted（扩展 [ADR-047](047-feature-surface-sprint.md)、[ADR-053](053-scene-entity-editing-and-map.md)）
- **关联**：`docs/06_WORKBENCH.md`（场景编辑：可视化地图/实体编辑）、`docs/DEVELOPER_PREVIEW.md`

## 背景

ADR-047 落地离线参数编辑与原子保存，ADR-053 落地实体增删复制与只读俯视地图点选。文档仍要求「可视化地图/实体编辑」，当前仍缺少撤销/重做与地图交互式编辑（缩放、平移、拖拽移动实体）。

## 决策

### 1. `SceneEditor` 有界撤销/重做历史
- 新增 `undo()/redo()/can_undo()/can_redo()/undo_depth()/redo_depth()`；成功提交的每次修改在 `commit()` 中压入「前一文档 + 前一 edit_count」快照（最多 128 条，超出丢弃最旧），新修改清空 redo 栈；`validate()/save_to_file()` 不改历史，`reset()` 清空两栈并恢复原始文档。
- `undo()/redo()` 恢复文档快照与 `edit_count`（因此 `dirty()` 与原始一致）；空栈返回 `false` 且不改变文档。历史为值语义 `SceneDefinition` 快照，不持有外部指针。

### 2. `SceneWorkspace` 撤销/重做与绝对坐标移动
- 新增 `undo()/redo()`：成功时清除 `saved`/`save_error`、`last_edit` 置 `"undo"/"redo"` 并刷新；空栈/未加载显式报错。
- 新增 `move_selected_to(x_m, y_m)`：保留选中实体 z，经 `set_entity_position` 严格校验（非有限坐标拒绝）并作为一次 edit 提交（供地图拖拽释放时一次性提交，不按鼠标移动逐步写历史）。
- `SceneWorkspaceState`/`scene_state.json` 新增 `undo_depth`、`redo_depth`。

### 3. 纯逻辑场景地图模块与图形交互
- 新增无 raylib 依赖的 `src/workbench_ui/scene_map.{hpp,cpp}`：
  - `SceneMapTransform::fitted(rect, arena)` 等比适配并居中；`to_screen()`/`to_world()`（世界 x 向右、y 向上）；`zoom_at(screen, factor)` 以光标下世界点不漂移为锚缩放并限制 zoom ∈ [0.5, 8.0]，平移/缩放后中心限制在竞技场范围；`pan(dx_px, dy_px)`。
  - `scene_entity_contains()` 圆柱（半径 `extent_x/2`）/旋转矩形足迹命中测试。
  - `SceneMapInteraction` 保存跨帧视图与手势状态（zoom/center、拖拽/平移），`ensure()` 在场景竞技场尺寸变化时重置视图，`reset()`/`clear_gestures()` 清理状态。
- 图形工作台 Scene 页：
  - 地图支持鼠标滚轮缩放、右键/中键拖动平移、左键拖拽实体（移动超过 3 px 进入拖拽，实时预览位置并在释放时调用 `move_selected_to` 提交一次编辑；失焦/未移动不提交）；地图绘制使用 scissor 裁剪到面板，页脚显示缩放比例与拖拽坐标预览。
  - 右栏底部新增 `Undo`/`Redo` 按钮（按历史深度启用/禁用），Scene 页支持 `Ctrl+Z`/`Ctrl+Y`。
  - 自动模式 `--scene-auto-ops=entities` 在删除后追加 `undo()` + `redo()` 往返（最终文档/计数不变）；`tools/poc/verify_scene_workspace.py` 新增 `--expect-undo-depth`/`--expect-redo-depth`。

## 验证

- Windows MSVC Debug / Release：`core.scene_editor` 284 项检查（含撤销/重做跨参数与实体生命周期、redo 清空、reset 清栈）、`core.workbench_logic` 495 项检查（含地图变换缩放/平移/命中与工作区 undo/redo/move）。
- 图形工作台自动模式：`--page=scene --scene-auto-ops=entities --scene-save=...` 运行 rc=0，`verify_scene_workspace.py --expect-entity-count 8 --expect-selected-id obstacle_barrel_1_copy --expect-undo-depth 4 --expect-redo-depth 0` PASS；截图确认地图页脚、Undo/Redo 按钮与布局正常。
- WSL `linux-gcc-debug` / `linux-gcc-sanitize`、`lint_cpp.py`、`check_docs.py`、`verify_baseline.py`、review rules：见验证报告。

## 后果与已知限制

- 撤销历史最多 128 条且保存整份文档快照；大型场景内存占用随历史线性增加。`save()` 不进入撤销历史；保存后 undo 会清除 `saved` 标志。
- 地图拖拽仅平移选中实体的 XY（保留 z），不支持拖拽旋转/缩放/多点，不检查越界/重叠，不在拖拽过程中自动吸附或碰撞避让；拖拽手势的鼠标事件未做自动化输入注入，由纯变换/命中单元测试、`move_selected_to` 状态测试与自动模式冒烟共同覆盖。
- 不提供地图内直接创建/删除实体（仍由 `AddObs`/`Del`）、路网拓扑编辑、可视化管理器或撤销树。

# ADR-053: 场景实体增删复制与俯视地图（Scene Workspace 二期）

- **日期**：2026-12-17
- **状态**：Accepted（扩展 [ADR-047](047-feature-surface-sprint.md)、[ADR-039](039-experimental-entity-behaviors.md)）
- **关联**：`docs/03_WORLD.md`（场景实体定义与一致性）、`docs/06_WORKBENCH.md`（场景编辑：数据文件为权威来源，首期加载/参数修改，后续可视化地图/实体编辑）、`docs/DEVELOPER_PREVIEW.md`

## 背景

ADR-047 落地了 Scene Workspace 首期（离线参数修改、严格 JSON 往返校验、原子保存与 `scene_state.json` 导出），并明确遗留「暂不支持实体增删或可视化地图/实体几何拖拽编辑」。本轮在不改变「数据文件为权威来源、编辑离线校验、不修改运行中世界会话」边界的前提下补齐实体生命周期编辑与俯视地图预览/点选。

## 决策

### 1. 核心 `SceneEditor` 实体生命周期
- 新增 `add_entity(EntityDefinition, error)`：拒绝空 id 与重复 id，候选文档仍经 `scene_to_json` → `load_scene_from_json` 严格往返校验（层归属、物理碰撞限物理层、QR 非空标签、正尺寸、有限数等），失败保留原文档与计数；成功提交并计数。
- 新增 `remove_entity(entity_id, error)`：未知 id 显式报错；成功从候选文档删除并计数。
- 新增 `duplicate_entity(entity_id, new_id, offset_m, error)`：未知源 id、空/重复新 id、非有限 offset 显式报错；复制源实体全部字段并应用有限世界坐标偏移（米），再经严格往返校验提交。
- `reset()` 恢复原始场景（含增删复制改动）；`save_to_file()` 路径与原子替换不变。

### 2. `SceneWorkspace` 实体操作
- `duplicate_selected()`：复制选中实体为 `<id>_copy`（冲突时追加 `_2` 等唯一后缀），位置 x 偏移 `+0.1 m`，成功后选中新实体；`last_edit="duplicate"`。
- `add_obstacle()`：在竞技场中心新增未标定示例现实障碍（`obstacle_added_1` 起唯一编号；physical / real_obstacle / box，0.4×0.4×0.5 m，`collidable=true`、`virtual_collidable=true`、三可见性开启、label `added_obstacle`），成功后选中新实体；`last_edit="add_obstacle"`。
- `remove_selected()`：删除选中实体，刷新后选中索引按剩余实体数量收敛；`last_edit="delete"`。
- 所有操作离线校验，失败保留原状态并写入 `state().error`；`reset_edits()` 可全部回退。

### 3. 图形工作台 Scene 页俯视地图与按钮
- 左栏拆分为实体列表与 `SCENE MAP (top-down, click selects)` 俯视地图面板：按竞技场尺寸等比适配（世界 x 向右、y 向上），绘制 0.5 m/1 m 网格、竞技场边框与各实体足迹（box/plane/zone 为按 yaw 旋转矩形、cylinder 为圆；按 kind 着色、不可见实体灰暗、选中实体强调描边）；点击实体足迹选择对应实体（与列表选择共用索引）。
- 右栏新增实体操作按钮 `Dup` / `Del` / `AddObs`（无实体时保留 `AddObs`）；状态栏给出操作结果与实体/编辑计数，底部提示与快捷键提示更新。
- 自动模式新增 `--scene-auto-ops=entities`（要求 `--auto-steps>0`；仅支持 `entities` 取值）：在既有选区 4 `position.x += 0.05` 之后依次执行 `duplicate_selected()`、`add_obstacle()`、`remove_selected()`、严格校验并保存；默认未指定时保持原自动流程不变。
- `tools/poc/verify_scene_workspace.py` 新增 `--expect-entity-id`（可重复）与 `--expect-absent-entity-id`（可重复），同时校验 `scene_state.json` 与保存 JSON。

## 验证

- Windows MSVC Debug / Release 全量构建 + CTest：52/52 PASS（`core.scene_editor` 237 项检查含增删复制、唯一/非空/非有限/层归属/QR 标签校验与复位；`core.workbench_logic` 404 项检查含 SceneWorkspace 复制/新增/删除/保存/复位与未配置状态）。
- 图形工作台构建与自动模式：`--page=scene --scene-auto-ops=entities --scene-save=... --auto-steps=40` 运行 rc=0，`verify_scene_workspace.py` PASS（截图、实体数 8、选中 `obstacle_barrel_1_copy`、保存 JSON 含复制实体且不含已删除的 `obstacle_added_1`）；未指定 `--scene-auto-ops` 的旧自动流程 PASS（实体数 7、选中 `obstacle_barrel_1`）。
- `lint_cpp.py`、`check_docs.py`、`verify_baseline.py`、review rules 门禁：见验证报告；Windows Release、WSL `linux-gcc-debug` 与 CI 复验见报告/CI。

## 后果与已知限制

- 仍为离线编辑：修改在下次场景加载/运行时生效，不热更新当前运行中的世界会话；不隐式覆盖源场景文件。
- 地图为只读俯视预览 + 点选（无拖拽几何编辑、无缩放/平移、无地图内直接增删或拓扑/路网编辑）；`AddObs` 仅添加固定尺寸的未标定示例现实障碍，不提供实体类型/层/形状选择器；无撤销/重做栈（`Reset` 恢复整份加载文档）。
- 新增实体仅做场景 JSON 严格一致性校验，不检查与既有实体的重叠、越界或物理合理性；障碍尺寸/位置为实验占位值，不是比赛规则或实车标定参数。

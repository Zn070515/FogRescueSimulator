# ADR-056: 场景实体距离反射率与布局诊断

- **日期**：2026-12-17
- **状态**：Accepted（扩展 [ADR-026](026-fog-attenuated-range-sensors.md)、[ADR-047](047-feature-surface-sprint.md)、[ADR-053](053-scene-entity-editing-and-map.md)、[ADR-055](055-scene-workspace-undo-and-map-interaction.md)）
- **关联**：`docs/03_WORLD.md`、`docs/04_TIME_AND_FIDELITY.md`（雷达/ToF 反射与测量误差）、`docs/06_WORKBENCH.md`（场景编辑后校验一致性）、`docs/DEVELOPER_PREVIEW.md`

## 背景

1. `docs/04_TIME_AND_FIDELITY.md` 要求雷达/ToF 模型考虑「几何视场、量程、遮挡、反射与测量误差」；此前距离传感器已有水平射线、FOV、量程、遮挡（最近命中）、白噪声/丢包、大气雾衰减与共享源扰动，但没有逐实体的反射率（return reflectivity）概念（ADR-026 曾列为未建模限制）。
2. `docs/06_WORKBENCH.md` 要求场景编辑后校验一致性；此前 Scene Workspace 仅做严格 JSON schema 往返校验，没有空间布局提示（实体越出竞技场、物理障碍互相重叠）。

## 决策

### 1. 逐实体实验性距离传感器反射率 `range_reflectivity`
- `EntityDefinition` 新增 `range_reflectivity`（默认 `1.0`），场景 JSON schema v1 增加可选字段 `"range_reflectivity"`：必须为有限数且位于 `[0, 1]`，否则 `SceneLoadError`；省略保持 1.0。`scene_to_json`/SceneEditor 序列化保留该字段。
- `SensorSuite` 构造时校验场景实体的 `range_reflectivity` 有限且在 `[0, 1]`；射线命中最近可见实体后记录其反射率，返回概率为 `reflectivity * exp(-extinction_per_m * range)`（雾关闭时仅 `reflectivity`）：
  - `reflectivity = 1` 且无雾：概率 1，不消耗随机数，旧行为逐位一致；
  - `reflectivity = 1` 且有雾：单次均匀抽样与旧实现等价；
  - `reflectivity = 0`：确定性不返回，不消耗随机数；
  - 其他取值：概率性丢弃（一次均匀抽样），随后才应用 `dropout_probability` 与距离/方位噪声。
- 该系数为未标定实验参数（材质/入射角/距离乘积等真实反射效应仍未建模），不区分雷达/ToF 波长，不改变命中距离；仅通过场景 JSON / SceneEditor / Scene Workspace 配置。
- `SceneEditor::set_entity_range_reflectivity(entity_id, value, error)` 校验未知实体、非有限值与 `[0, 1]` 范围后经严格往返提交；`SceneEntityInfo`/`scene_state.json` 导出字段；Scene 页新增 `range_reflectivity` ±0.1 行（`SceneWorkspace::adjust_reflectivity` 钳制到 `[0, 1]`）。

### 2. Scene Workspace 非阻塞布局诊断
- `SceneEditor::layout_warnings()` 返回 `SceneLayoutWarning { code, entity_id, other_entity_id, message }`（不阻止加载/保存）：
  - `out_of_arena`：实体足迹（圆柱为 `extent_x/2` 圆，其他形状为按 yaw 旋转矩形的 AABB）超出 `[0, arena_width] × [0, arena_height]`（容差 1e-9）；
  - `physical_overlap`：两个 `physical` 层且 `collidable` 的实体通过共享 `entity_vs_entity_xy`（含垂直跨度重叠）判定重叠。
- `SceneWorkspace::refresh()` 刷新 `state_.layout_warnings`；`scene_state.json` 导出 `layout_warning_count` 与 `layout_warnings` 数组；Scene 页状态行显示 `layout_warnings=N` 与首条黄色警告。`tools/poc/verify_scene_workspace.py` 新增 `--expect-layout-warning-count`。
- 诊断仅为编辑期提示，不改变严格加载校验规则，也不自动修改场景。

## 验证

- Windows MSVC Debug / Release 全量构建 + CTest：52/52 PASS（`core.scene` 94 项、`core.sensors` 226 项、`core.scene_editor` 318 项、`core.workbench_logic` 514 项检查）。
- 图形工作台自动模式：`--page=scene --scene-auto-ops=entities` 运行 rc=0，`verify_scene_workspace.py --expect-layout-warning-count 1 --expect-undo-depth 4 --expect-redo-depth 0 ...` PASS（复制的障碍与桶重叠产生 1 条 `physical_overlap` 警告；截图确认 `range_reflectivity` 行与黄色布局警告显示正常）。
- WSL `linux-gcc-debug` / `linux-gcc-sanitize`（ASan+UBSan）、`lint_cpp.py`、`check_docs.py`、`verify_baseline.py`、review rules：见验证报告。

## 后果与已知限制

- `range_reflectivity` 是单标量返回概率近似：不建模入射角/双向反射分布/材质频率响应/多径/镜面反射/传感器波长差异，也不影响距离测量值；默认 1.0 保持既有场景与测试行为不变，全部未标定（A12 BLOCKED）。
- 布局诊断仅检查静态场景定义的轴对齐包围盒越界与物理可碰撞实体两两重叠；不检测虚拟层重叠（如雾区覆盖道路属有意设计）、不检查道路拓扑/连通性/语义冲突，也不阻断保存；复制实体默认 +0.1 m 偏移可能触发重叠警告（提示而非错误）。

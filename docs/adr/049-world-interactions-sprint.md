# ADR-049: 世界交互补齐（实体-实体重叠事件与实验性实体避让行为）

- **日期**：2026-12-17
- **状态**：Accepted（扩展 [ADR-025](025-entity-paths-and-collision-events.md)、[ADR-039](039-experimental-entity-behaviors.md)、[ADR-044](044-system-correctness-sprint.md)）
- **关联**：`docs/03_WORLD.md`、`docs/06_WORKBENCH.md`、`docs/DEVELOPER_PREVIEW.md`

## 背景

README「尚未完成」与 `docs/03_WORLD.md` 指出实体交互缺口：仅有两类脚本化实体行为（停留/遇车让行）与车辆-实体碰撞事件，缺少实体-实体重叠事件及实体间避让。官方规则、车辆动力学与物理接触响应参数仍未知，因此只能补齐**显式标记为实验/未标定**的客观事件与离散避让行为，不得虚构物理推挤/判罚。

## 决策

### 1. 实体足迹重叠几何（`core/geometry`）
- 新增 `entity_vs_entity_xy`：`kCylinder` 按圆（半径 extent_x/2），其余形状按定向矩形（extent_x × extent_y，随 yaw 旋转）；要求垂直跨度 `[z, z+extent_z]` 重叠且 2D 足迹重叠。
- 盒-盒使用分离轴（4 轴）求最小重叠深度；圆-圆、圆-盒按最近点距离；零穿透（恰好相切）不算重叠；非有限输入安全返回不重叠。
- 作为共享几何查询与既有车辆包围圆查询并列，避免碰撞与测距各写一套近似。

### 2. 实体-实体重叠事件（`core/collision`、`core/runtime`、`core/workbench`）
- `CollisionConfig.detect_entity_pairs`（默认 `false`，实验性 opt-in）；`EntityPairCollisionEvent{time_ns, entity_a_id/b_id, layer, kind_a/b, interaction, penetration_m, positions}`。
- `CollisionDetector::update_entity_pairs` 对同层、同交互类别（物理可碰撞或虚拟可碰撞）实体按声明顺序两两检测；**至少一方运行态位置/朝向偏离静态放置**才参与（避免静态场景绘制重叠被当作碰撞事件），非 active 实体跳过；沿触发（持续重叠不重复，分离后再重叠重新触发），`reset()` 清空状态；禁用 `detect_entity_pairs` 或 `enabled=false` 返回空。
- Runtime 每物理步在提交快照前计算 pair 事件，进入有界历史 `entity_pair_collision_events()`（与 `max_collision_events` 共用容量）/单调计数与 `on_entity_pair_collision` 回调，`reset()` 清空。
- Workbench 记录实验日志事件 `entity_pair_collision`（含双方 ID/kind/layer/interaction/penetration/坐标/uncalibrated=true），遥测与状态导出 `entity_pair_collision_events_recorded`；Manifest `run_config.collisions.entity_pairs_enabled` 记录配置，`fogrescue_resim` 重建并通过既有归一化事件对比复现。
- 图形工作台 CLI 新增 `--entity-collisions=on|off`（启用碰撞配置并打开实体对检测）；仅记录事件，不施加物理碰撞响应、不改变运动或任务判罚。

### 3. 实验性实体避让行为 `avoid_entities`（`core/entity_dynamics`）
- `EntityBehaviorMode` 新增 `kAvoidEntities`；`EntityBehaviorSpec` 新增 `avoid_distance_m` 与 `avoid_entity_ids`（复用 `resume_delay_s` 作为离开后冷却时间）。
- 严格校验：`avoid_entities` 需要 `avoid_distance_m > 0`、非空且去重/非自身/均存在于场景的 `avoid_entity_ids`、`yield_distance_m == 0`；其他行为拒绝任何非零 avoid 参数；JSON schema v1 增加 `avoid_distance_m`、`avoid_entity_ids` 字段与 `"avoid_entities"` 值，未知字段/未知实体/非法目标显式报错。
- `EntityDynamicsEngine::update_step` 在每步前计算各实体当前参考位姿（行为实体用当前路径距离，路径/常速度实体按 elapsed 求值），避让行为若任一显式目标（active 且距离有限）在 `avoid_distance_m` 内则暂停并刷新冷却计时；离开目标后按 `resume_delay_s` 冷却恢复。使用目标的当前步位姿（确定性的离散步近似，后处理实体观察到目标前一步/更新后位姿），不做意图规划、相互协商或路径重规划。
- 新增示例 `config/behaviors/exp_crossing_avoidance.json`；Manifest `entity_dynamics.behaviors` 记录 `behavior=avoid_entities`、`avoid_distance_m`、`avoid_entity_ids`，`fogrescue_resim` 重建并对比（行为重仿真测试包含 `avoid_entities` 实体）。

## 验证

- Windows MSVC Debug / Release 全量构建 + CTest：50/50 PASS（`core.collision`、`core.entity_dynamics`、`core.resimulation` 扩充，覆盖几何重叠/切触/垂直分离/旋转盒/圆柱、沿触发/静态排除/层分类/reset/禁用、Runtime+Workbench 日志遥测、避让暂停与冷却恢复、参数/JSON/示例校验与 Manifest 重建）。
- `tools/lint_cpp.py`、`tools/check_docs.py`、`tools/verify_baseline.py`、review rules 门禁：见验证报告。
- 图形工作台构建与 WSL Sanitizer/TSan/覆盖率/clang-tidy/LoongArch：见验证报告（未运行项由 CI 复验）。

## 后果与已知限制

- 实体-实体事件仅为客观几何重叠记录，不实现物理碰撞响应（推挤、阻挡、能量损失、车辆动量变化）；官方判罚规则仍未确认。
- 车辆-实体碰撞仍使用未标定包围圆；实体-实体使用定向盒/圆足迹，二者精度模型不同，不可混用为标定结论。
- `avoid_entities` 是显式目标列表的离散步暂停行为，不是完整行人行为机/意图规划/社交避让；两个互相避让的实体会按处理顺序使用先后步位姿，可能出现同步停顿，需通过目标列表设计避免；yield/avoid 距离为参考点平面距离。
- 尚未实现信号灯规则、复杂路径重规划、实体-实体碰撞响应或官方规则语义；A11/A12 仍 BLOCKED。
